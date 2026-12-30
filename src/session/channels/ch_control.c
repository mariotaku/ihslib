/*
 *  _____  _   _  _____  _  _  _     
 * |_   _|| | | |/  ___|| |(_)| |     Steam    
 *   | |  | |_| |\ `--. | | _ | |__     In-Home
 *   | |  |  _  | `--. \| || || '_ \      Streaming
 *  _| |_ | | | |/\__/ /| || || |_) |       Library
 *  \___/ \_| |_/\____/ |_||_||_.__/
 *
 * Copyright (c) 2022 Mariotaku <https://github.com/mariotaku>.
 * 
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 * 
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "ch_control.h"

#include <stdlib.h>
#include <string.h>

#include "crypto.h"
#include "session/frame.h"
#include "session/window.h"
#include "ch_discovery.h"

#include "session/session_pri.h"
#include "protobuf/pb_utils.h"

#include "ihs_buffer_ext.h"

/* The largest message, in bytes */
#define CONTROL_MESSAGE_MAX (1024 * 1024)
/*
 * Packets to hold. A message is only read once all of its packets are here, and the largest one takes about 750. What
 * arrives behind a missing packet waits here too.
 */
#define CONTROL_WINDOW_CAPACITY 1024

static bool IsMessageEncrypted(EStreamControlMessage type);

static size_t EncryptedMessageCapacity(size_t plainSize);

static void OnControlInit(IHS_SessionChannel *channel, const void *data);

static void OnControlDeinit(IHS_SessionChannel *channel);

static void OnControlReceived(IHS_SessionChannel *channel, IHS_SessionPacket *packet);

static void TrackHostTimestamp(IHS_SessionChannelControl *control, uint32_t sendTimestamp);

static void Acknowledge(IHS_SessionChannel *channel, uint16_t receivedId);

/* Defined non-statically (declared in ch_control.h) so tests can drive the
 * dispatcher directly without constructing a full IHS_SessionPacket. */

static void OnServerHandshake(IHS_SessionChannel *channel, const CServerHandshakeMsg *message);

static void OnSetClientConfig(IHS_SessionChannel *channel, const CSetStreamingClientConfig *message);

static void OnSetSpectatorMode(IHS_SessionChannel *channel, const CSetSpectatorModeMsg *message);

static void OnSetQoS(IHS_SessionChannel *channel, const CSetQoSMsg *message);

static const char *ControlMessageTypeName(EStreamControlMessage type);

static const IHS_SessionChannelClass ChannelClass = {
        .init = OnControlInit,
        .deinit = OnControlDeinit,
        .received = OnControlReceived,
        .instanceSize = sizeof(IHS_SessionChannelControl)
};

IHS_SessionChannel *IHS_SessionChannelControlCreate(IHS_Session *session) {
    return IHS_SessionChannelCreate(&ChannelClass, session, IHS_SessionChannelTypeControl, IHS_SessionChannelIdControl,
                                    NULL);
}

bool IHS_SessionChannelControlSend(IHS_SessionChannel *channel, EStreamControlMessage type,
                                   const ProtobufCMessage *message, int32_t packetId) {
    assert(channel->id == IHS_SessionChannelIdControl);
    IHS_SessionChannelControl *control = (IHS_SessionChannelControl *) channel;
    size_t messageCapacity = protobuf_c_message_get_packed_size(message);
    bool ret;
    const ProtobufCEnumValue *value = protobuf_c_enum_descriptor_get_value(&estream_control_message__descriptor,
                                                                           type);
    enum IHS_LogLevel logLevel;
    switch (type) {
        case k_EStreamControlRemoteHID:
            logLevel = IHS_LogLevelVerbose;
            break;
        default:
            logLevel = IHS_LogLevelDebug;
            break;
    }
    // The packet id and the encryption sequence must advance together, and the wire order has to
    // match the sequence order — so the lock covers allocation, encryption and queueing, not just
    // the two counters. Interleaving hands one message a sequence the host cannot place; it drops
    // that message as a decrypt failure without acknowledging it, and we retransmit into the void.
    IHS_MutexLock(control->sendLock);
    IHS_SessionFrame frame;
    // Build the whole body before taking a packet id: an id or sequence skipped on this reliable channel would leave
    // the host waiting forever
    bool built = IHS_SessionFrameBodyInitialize(&frame.body, true) && IHS_BufferAppendUInt8(&frame.body, type) != 0;
    if (built && IsMessageEncrypted(type)) {
        size_t cipherSize = EncryptedMessageCapacity(messageCapacity);
        uint8_t *serialized = calloc(1, messageCapacity > 0 ? messageCapacity : 1);
        uint8_t *cipher = IHS_BufferPointerForAppend(&frame.body, cipherSize);
        built = serialized != NULL && cipher != NULL;
        if (built) {
            size_t serializedLen = protobuf_c_message_pack(message, serialized);
            if (IHS_SessionFrameEncrypt(channel->session, serialized, serializedLen, cipher, &cipherSize,
                                        control->sendEncryptSequence++) != 0) {
                free(serialized);
                IHS_SessionFrameClear(&frame, true);
                IHS_SessionLog(channel->session, IHS_LogLevelError, "Control", "Failed to encrypt payload\n");
                // Unlock first: disconnect runs channel teardown, and nothing holding this lock should
                // be on the stack when it does.
                IHS_MutexUnlock(control->sendLock);
                IHS_SessionDisconnect(channel->session);
                return false;
            }
            frame.body.size += cipherSize;
        }
        free(serialized);
    } else if (built) {
        built = IHS_BufferAppendMessage(&frame.body, message) == messageCapacity;
    }
    if (!built) {
        IHS_SessionFrameClear(&frame, true);
        IHS_MutexUnlock(control->sendLock);
        IHS_SessionLog(channel->session, IHS_LogLevelError, "Control", "No room for %s of %zu bytes, not sent",
                       value->name, messageCapacity);
        return false;
    }
    IHS_SessionChannelInitializePacketHeader(channel, &frame.header, IHS_SessionPacketTypeReliable, true, packetId);
    IHS_SessionLog(channel->session, logLevel, "Control", "Send control message: %s, id=%u", value->name,
                   frame.header.packetId);
    ret = IHS_SessionChannelQueueFrame(channel, &frame, true);
    IHS_SessionFrameClear(&frame, true);
    IHS_MutexUnlock(control->sendLock);
    if (!ret) {
        // Part of the message may be queued already, and the reliable stream can't be repaired
        IHS_SessionLog(channel->session, IHS_LogLevelError, "Control", "Failed to queue %s", value->name);
        IHS_SessionDisconnect(channel->session);
    }
    return ret;
}

void IHS_SessionChannelControlHandshake(IHS_SessionChannel *channel, bool networkTest) {
    // Idempotent — a duplicate ConnectACK on the wire can re-trigger this; skip if we're
    // already past the handshake phase.
    if (channel->session->state.connectionState >= IHS_SessionConnectionStateHandshaking) {
        return;
    }
    channel->session->state.connectionState = IHS_SessionConnectionStateHandshaking;
    CClientHandshakeMsg message = CCLIENT_HANDSHAKE_MSG__INIT;
    CStreamingClientHandshakeInfo handshakeInfo = CSTREAMING_CLIENT_HANDSHAKE_INFO__INIT;
    if (networkTest) {
        PROTOBUF_C_SET_VALUE(handshakeInfo, network_test, true);
    }
    message.info = &handshakeInfo;
    IHS_SessionChannelControlSend(channel, k_EStreamControlClientHandshake, (const ProtobufCMessage *) &message,
                                  IHS_PACKET_ID_NEXT);
}

static void OnControlInit(IHS_SessionChannel *channel, const void *data) {
    IHS_UNUSED(data);
    IHS_SessionChannelControl *control = (IHS_SessionChannelControl *) channel;
    control->sendLock = IHS_MutexCreate();
    control->framePacketWindow = IHS_SessionPacketsWindowCreate(CONTROL_WINDOW_CAPACITY);
    // Otherwise a lost first packet would go unnoticed
    IHS_SessionPacketsWindowExpect(control->framePacketWindow, 0);
}

static void OnControlDeinit(IHS_SessionChannel *channel) {
    IHS_SessionChannelControl *control = (IHS_SessionChannelControl *) channel;
    IHS_SessionPacketsWindowDestroy(control->framePacketWindow);
    IHS_MutexDestroy(control->sendLock);
}

static void OnControlReceived(IHS_SessionChannel *channel, IHS_SessionPacket *packet) {
    IHS_SessionChannelControl *control = (IHS_SessionChannelControl *) channel;
    IHS_SessionPacketsWindow *window = control->framePacketWindow;
    switch (packet->header.type) {
        case IHS_SessionPacketTypeReliable:
        case IHS_SessionPacketTypeReliableFrag:
            TrackHostTimestamp(control, packet->header.sendTimestamp);
            // It isn't acknowledged then, so the host sends it again
            if (!IHS_SessionPacketsWindowAdd(window, packet)) {
                IHS_SessionLog(channel->session, IHS_LogLevelDebug, "Control", "No room for packet %u yet",
                               packet->header.packetId);
            }
            Acknowledge(channel, packet->header.packetId);
            break;
        case IHS_SessionPacketTypeACK:
        case IHS_SessionPacketTypeNACK:
            // Stop retransmit of the packet
            break;
        default:
            // Other items should not come here
            IHS_SessionLog(channel->session, IHS_LogLevelError, "Control", "Unrecognized packet %u\n",
                           packet->header.type);
            IHS_SessionDisconnect(channel->session);
            break;
    }
    IHS_SessionFrame frame;
    IHS_BufferInit(&frame.body, 1024, CONTROL_MESSAGE_MAX);

    for (; IHS_SessionPacketsWindowPoll(window, &frame); IHS_SessionPacketsWindowReleaseFrame(&frame)) {
        EStreamControlMessage type = *IHS_BufferPointer(&frame.body);
        IHS_BufferOffsetBy(&frame.body, 1);
        if (IsMessageEncrypted(type)) {
            IHS_Buffer plain;
            IHS_BufferInit(&plain, 1024, CONTROL_MESSAGE_MAX);
            uint64_t expectSequence = control->recvEncryptSequence++, actualSequence;
            switch (IHS_SessionFrameDecrypt(channel->session, &frame.body, &plain, expectSequence, &actualSequence)) {
                case IHS_SessionPacketResultOK: {
                    IHS_SessionChannelControlOnMessageReceived(channel, type, &plain, &frame.header);
                    break;
                }
                case IHS_SessionFrameDecryptHashMismatch:
                case IHS_SessionFrameDecryptOldSequence: {
                    // Ignore this packet
                    break;
                }
                case IHS_SessionFrameDecryptSequenceMismatch: {
                    IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control",
                                   "Mismatched message sequence %llu (expect %llu). id=%d, retransmit=%d, type=%s",
                                   actualSequence, expectSequence, frame.header.packetId, frame.header.retransmitCount,
                                   ControlMessageTypeName(type));
                    control->recvEncryptSequence = actualSequence + 1;
                    break;
                }
                case IHS_SessionFrameDecryptFailed: {
                    IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control",
                                   "Failed to decrypt control message. id=%d, retransmit=%d, type=%s",
                                   frame.header.packetId, frame.header.retransmitCount, ControlMessageTypeName(type));
                    break;
                }
            }
            IHS_BufferClear(&plain, true);
        } else {
            IHS_SessionChannelControlOnMessageReceived(channel, type, &frame.body, &frame.header);
        }
    }

    IHS_BufferClear(&frame.body, true);
}

static void TrackHostTimestamp(IHS_SessionChannelControl *control, uint32_t sendTimestamp) {
    if (control->hasHostTimestamp && (int32_t) (sendTimestamp - control->hostTimestamp) <= 0) {
        return;
    }
    control->hasHostTimestamp = true;
    control->hostTimestamp = sendTimestamp;
    control->hostTimestampReceived = IHS_SessionPacketTimestamp();
}

/**
 * Steam takes an ACK to cover every packet up to its id, and never sends those again. So it names the last packet with
 * no gap before it, when that moves on, or again when an old packet comes again because our ACK got lost.
 */
static void Acknowledge(IHS_SessionChannel *channel, uint16_t receivedId) {
    IHS_SessionChannelControl *control = (IHS_SessionChannelControl *) channel;
    uint16_t last = IHS_SessionPacketsWindowLastInOrder(control->framePacketWindow);
    if (!control->acknowledged) {
        // The window expects packet 0, so this is what it says before that one came
        if (last == UINT16_MAX) {
            return;
        }
    } else if (last == control->acknowledgedId && (int16_t) (receivedId - last) > 0) {
        return;
    }
    control->acknowledged = true;
    control->acknowledgedId = last;
    // The host's own clock, moved on by the time we held it, so that it can tell the round trip time
    uint32_t held = IHS_SessionPacketTimestamp() - control->hostTimestampReceived;
    IHS_SessionChannelPacketAck(channel, last, control->hostTimestamp + held);
}

void IHS_SessionChannelControlOnMessageReceived(IHS_SessionChannel *channel, EStreamControlMessage type,
                                                IHS_Buffer *payload, const IHS_SessionPacketHeader *header) {
    switch (type) {
        case k_EStreamControlServerHandshake: {
            CServerHandshakeMsg *message = IHS_UNPACK_BUFFER(cserver_handshake_msg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CServerHandshakeMsg");
                break;
            }
            OnServerHandshake(channel, message);
            cserver_handshake_msg__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlAuthenticationResponse: {
            IHS_SessionChannelControlOnAuthentication(channel, type, payload, header);
            break;
        }
        case k_EStreamControlNegotiationInit:
        case k_EStreamControlNegotiationSetConfig: {
            IHS_SessionChannelControlOnNegotiation(channel, type, payload, header);
            break;
        }
        case k_EStreamControlSetStreamingClientConfig: {
            CSetStreamingClientConfig *message = IHS_UNPACK_BUFFER(cset_streaming_client_config__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CSetStreamingClientConfig");
                break;
            }
            OnSetClientConfig(channel, message);
            cset_streaming_client_config__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlSetSpectatorMode: {
            CSetSpectatorModeMsg *message = IHS_UNPACK_BUFFER(cset_spectator_mode_msg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CSetSpectatorModeMsg");
                break;
            }
            OnSetSpectatorMode(channel, message);
            cset_spectator_mode_msg__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlStartAudioData:
        case k_EStreamControlStopAudioData: {
            IHS_SessionChannelControlOnAudio(channel, type, payload, header);
            break;
        }
        case k_EStreamControlStartMicrophoneData:
        case k_EStreamControlStopMicrophoneData: {
            IHS_SessionChannelControlOnMicrophone(channel, type, payload, header);
            break;
        }
        case k_EStreamControlStartVideoData:
        case k_EStreamControlStopVideoData:
        case k_EStreamControlVideoEncoderInfo:
        case k_EStreamControlSetCaptureSize:
        case k_EStreamControlSetTargetFramerate:
        case k_EStreamControlSetTargetBitrate:
        case k_EStreamControlSetQualityOverride:
        case k_EStreamControlSetBitrateOverride:
        case k_EStreamControlEnableHighResCapture:
        case k_EStreamControlDisableHighResCapture: {
            IHS_SessionChannelControlOnVideo(channel, type, payload, header);
            break;
        }
        case k_EStreamControlSetQoS: {
            CSetQoSMsg *message = IHS_UNPACK_BUFFER(cset_qo_smsg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CSetQoSMsg");
                break;
            }
            OnSetQoS(channel, message);
            cset_qo_smsg__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlShowCursor:
        case k_EStreamControlHideCursor:
        case k_EStreamControlSetCursor:
        case k_EStreamControlGetCursorImage:
        case k_EStreamControlSetCursorImage:
        case k_EStreamControlDeleteCursor: {
            IHS_SessionChannelControlOnCursor(channel, type, payload, header);
            break;
        }
        case k_EStreamControlSetKeymap: {
            CSetKeymapMsg *message = IHS_UNPACK_BUFFER(cset_keymap_msg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CSetKeymapMsg");
                break;
            }
            const IHS_StreamInputCallbacks *callbacks = channel->session->callbacks.input;
            void *context = channel->session->callbackContexts.input;
            /* Steam treats SetKeymap as an overlay-relabel hint, not a translation
             * table for keystrokes the client sends back. Convert each protobuf
             * row into a stable C-struct so the caller doesn't need to depend on
             * the generated protobuf headers, then hand it to the callback. */
            if (callbacks && callbacks->setKeymap && message->keymap != NULL) {
                size_t n = message->keymap->n_entries;
                IHS_KeymapEntry *entries = n > 0 ? calloc(n, sizeof(IHS_KeymapEntry)) : NULL;
                if (n == 0 || entries != NULL) {
                    for (size_t i = 0; i < n; i++) {
                        CStreamingKeymapEntry *src = message->keymap->entries[i];
                        IHS_KeymapEntry *dst = &entries[i];
                        dst->scancode = src->has_scancode ? src->scancode : 0;
                        dst->normal_keycode = src->has_normal_keycode ? src->normal_keycode : 0;
                        dst->shift_keycode = src->has_shift_keycode ? src->shift_keycode : 0;
                        dst->capslock_keycode = src->has_capslock_keycode ? src->capslock_keycode : 0;
                        dst->shift_capslock_keycode = src->has_shift_capslock_keycode
                                                    ? src->shift_capslock_keycode : 0;
                        dst->altgr_keycode = src->has_altgr_keycode ? src->altgr_keycode : 0;
                        dst->altgr_shift_keycode = src->has_altgr_shift_keycode ? src->altgr_shift_keycode : 0;
                        dst->altgr_capslock_keycode = src->has_altgr_capslock_keycode
                                                    ? src->altgr_capslock_keycode : 0;
                        dst->altgr_shift_capslock_keycode = src->has_altgr_shift_capslock_keycode
                                                          ? src->altgr_shift_capslock_keycode : 0;
                    }
                    callbacks->setKeymap(channel->session, entries, n, context);
                }
                free(entries);
            }
            cset_keymap_msg__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlSetCapslock: {
            CSetCapslockMsg *message = IHS_UNPACK_BUFFER(cset_capslock_msg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CSetCapslockMsg");
                break;
            }
            bool pressed = message->has_pressed ? message->pressed : false;
            IHS_SessionLog(channel->session, IHS_LogLevelDebug, "Control", "SetCapsLock(%s)",
                           pressed ? "on" : "off");
            const IHS_StreamInputCallbacks *callbacks = channel->session->callbacks.input;
            if (callbacks && callbacks->setCapsLock) {
                callbacks->setCapsLock(channel->session, pressed, channel->session->callbackContexts.input);
            }
            cset_capslock_msg__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlSetTitle: {
            CSetTitleMsg *message = IHS_UNPACK_BUFFER(cset_title_msg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CSetTitleMsg");
                break;
            }
            IHS_SessionLog(channel->session, IHS_LogLevelInfo, "Control", "Set title: %s", message->text);
            cset_title_msg__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlSetActivity: {
            CSetActivityMsg *message = IHS_UNPACK_BUFFER(cset_activity_msg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CSetActivityMsg");
                break;
            }
            IHS_SessionActivityInfo info = {
                    // The field is optional; the wire default when absent is Idle.
                    .activity = (IHS_SessionActivity) (message->has_activity ? message->activity
                                                                            : k_EStreamActivityIdle),
                    .appId = message->has_appid ? message->appid : 0,
                    .gameId = message->has_gameid ? message->gameid : 0,
            };
            if (message->game_name != NULL) {
                // Truncate rather than reject: a name too long to store is no reason to lose the
                // app id, which is the field callers actually act on.
                strncpy(info.gameName, message->game_name, sizeof(info.gameName) - 1);
            }
            IHS_SessionLog(channel->session, IHS_LogLevelInfo, "Control",
                           "Set activity: %u, appid=%u, game=%s", info.activity, info.appId,
                           info.gameName);
            cset_activity_msg__free_unpacked(message, NULL);
            IHS_SessionSetActivity(channel->session, &info);
            break;
        }
        case k_EStreamControlSetIcon:
            break;
        case k_EStreamControlRemoteHID: {
            CRemoteHIDMsg *message = IHS_UNPACK_BUFFER(cremote_hidmsg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CRemoteHIDMsg");
                break;
            }
            if (message->has_data) {
                CHIDMessageToRemote *hid = chidmessage_to_remote__unpack(NULL, message->data.len, message->data.data);
                if (hid != NULL) {
                    IHS_SessionChannelControlOnHIDMsg(channel, hid);
                    chidmessage_to_remote__free_unpacked(hid, NULL);
                } else {
                    IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control",
                                   "Malformed CHIDMessageToRemote inside CRemoteHIDMsg");
                }
            }
            cremote_hidmsg__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlControllerConfigMsg: {
            CControllerConfigMsg *message = IHS_UNPACK_BUFFER(ccontroller_config_msg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "Malformed CControllerConfigMsg");
                break;
            }
            ccontroller_config_msg__free_unpacked(message, NULL);
            break;
        }
        case k_EStreamControlControllerPersonalizationUpdate: {
            CControllerPersonalizationUpdateMsg *message = IHS_UNPACK_BUFFER(
                    ccontroller_personalization_update_msg__unpack, payload);
            if (message == NULL) {
                IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control",
                               "Malformed CControllerPersonalizationUpdateMsg");
                break;
            }
            ccontroller_personalization_update_msg__free_unpacked(message, NULL);
            break;
        }
        default: {
            IHS_SessionLog(channel->session, IHS_LogLevelInfo, "Control", "Unhandled control message: %s",
                           ControlMessageTypeName(type));
            break;
        }
    }
}


static void OnServerHandshake(IHS_SessionChannel *channel, const CServerHandshakeMsg *message) {
    if (message->info == NULL) {
        IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "ServerHandshake missing info");
        return;
    }
    IHS_Session *session = channel->session;
    // Drop stale ServerHandshakes that arrive after we've moved on to auth/negotiation.
    if (session->state.connectionState != IHS_SessionConnectionStateHandshaking) {
        return;
    }
    if (message->info->has_mtu) {
        session->state.mtu = message->info->mtu;
    } else {
        session->state.mtu = 1500;
    }
    IHS_SessionChannelControlRequestAuthentication(channel);
}

static void OnSetClientConfig(IHS_SessionChannel *channel, const CSetStreamingClientConfig *message) {
    const CStreamingClientConfig *config = message->config;
    if (config == NULL) {
        IHS_SessionLog(channel->session, IHS_LogLevelWarn, "Control", "SetStreamingClientConfig missing config");
        return;
    }
    IHS_Session *session = channel->session;
    // Mirror Steam's BStreamingInput/Audio/Video reading from the negotiated client config.
    // Each flag is only updated if the server actually included it; absent fields keep the
    // current value (which started at true at session creation).
    if (config->has_enable_input_streaming) {
        session->state.streamingInput = config->enable_input_streaming;
    }
    if (config->has_enable_audio_streaming) {
        session->state.streamingAudio = config->enable_audio_streaming;
    }
    if (config->has_enable_video_streaming) {
        session->state.streamingVideo = config->enable_video_streaming;
    }
    IHS_SessionLog(session, IHS_LogLevelDebug, "Control",
                   "Set client config. input=%u audio=%u video=%u enable_video_hevc=%u",
                   session->state.streamingInput, session->state.streamingAudio,
                   session->state.streamingVideo, config->enable_video_hevc);
}

bool IHS_SessionInputEnabled(IHS_Session *session) {
    // Every reference sender gates on both IsStreaming @ 0x1f4aa4 (session state == 6) and
    // BStreamingInput @ 0x1f4a74. Checking only the second would let input onto the wire before the
    // session is live, because streamingInput defaults to true until the host's config arrives.
    return session->state.connectionState == IHS_SessionConnectionStateConnected &&
           session->state.streamingInput;
}

static void OnSetSpectatorMode(IHS_SessionChannel *channel, const CSetSpectatorModeMsg *message) {
    IHS_SessionLog(channel->session, IHS_LogLevelDebug, "Control", "Set client config. spectator_mode=%u",
                   message->enabled);
}

static void OnSetQoS(IHS_SessionChannel *channel, const CSetQoSMsg *message) {
    IHS_SessionLog(channel->session, IHS_LogLevelDebug, "Control", "Set QoS config. use_qos=%u",
                   message->use_qos);
}

static bool IsMessageEncrypted(EStreamControlMessage type) {
    switch (type) {
        case k_EStreamControlClientHandshake:
        case k_EStreamControlServerHandshake:
        case k_EStreamControlAuthenticationRequest:
        case k_EStreamControlAuthenticationResponse:
            return false;
        default:
            return true;
    }
}

static size_t EncryptedMessageCapacity(size_t plainSize) {
    /* iv + pkcs7pad(sequence + plain) */
    return 16 + ((plainSize + sizeof(uint64_t)) / IHS_CRYPTO_AES_BLOCK_SIZE + 1) * IHS_CRYPTO_AES_BLOCK_SIZE;
}

static const char *ControlMessageTypeName(EStreamControlMessage type) {
    const ProtobufCEnumValue *value = protobuf_c_enum_descriptor_get_value(&estream_control_message__descriptor,
                                                                           type);
    return value ? value->name : "unknown";
}