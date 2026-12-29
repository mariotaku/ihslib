/*
 *  _____  _   _  _____  _  _  _
 * |_   _|| | | |/  ___|| |(_)| |     Steam
 *   | |  | |_| |\ `--. | | _ | |__     In-Home
 *   | |  |  _  | `--. \| || || '_ \      Streaming
 *  _| |_ | | | |/\__/ /| || || |_) |       Library
 *  \___/ \_| |_/\____/ |_||_||_.__/
 *
 * Copyright (c) 2026 Mariotaku <https://github.com/mariotaku>.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

/*
 * The picture size, frame rate, bitrate and codecs an application asks for must reach the host, and an application that
 * asks for nothing must get what it always got.
 */

#include <assert.h>
#include <string.h>

#include "session/window.h"
#include "session/frame.h"
#include "session/session_pri.h"
#include "session/channels/channel.h"
#include "session/channels/ch_control.h"
#include "protobuf/remoteplay.pb-c.h"
#include "protobuf/pb_utils.h"
#include "ihs_buffer_ext.h"
#include "ihs_queue.h"

#include "test_session.h"

/** Mirrors the definition in session.c; IHS_QueueItem is deliberately owner-defined. */
typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

static void OnConfiguring(IHS_Session *session, IHS_SessionConfig *config, void *context) {
    (void) session;
    // Nothing is set yet, so an application only fills in what it wants to change
    assert(config->maxWidth == 0 && config->maxHeight == 0 && config->maxFramerate == 0 && config->maxBitrateKbps == 0);
    assert(!config->enableHevc);
    const IHS_SessionConfig *wanted = context;
    config->enableHevc = wanted->enableHevc;
    config->maxWidth = wanted->maxWidth;
    config->maxHeight = wanted->maxHeight;
    config->maxFramerate = wanted->maxFramerate;
    config->maxBitrateKbps = wanted->maxBitrateKbps;
}

static const IHS_StreamSessionCallbacks Callbacks = {.configuring = OnConfiguring};

/** Has a session answer the host's offer, and returns the answer. Free with cnegotiation_set_config_msg__free_unpacked */
static CNegotiationSetConfigMsg *Negotiate(const IHS_SessionConfig *wanted) {
    IHS_Session *session = IHS_TestSessionCreate();
    if (wanted != NULL) {
        IHS_SessionSetSessionCallbacks(session, &Callbacks, (void *) wanted);
    }
    session->state.connectionState = IHS_SessionConnectionStateNegotiating;

    EStreamVideoCodec codecs[] = {k_EStreamVideoCodecH264};
    CNegotiationInitMsg offer = CNEGOTIATION_INIT_MSG__INIT;
    offer.n_supported_video_codecs = 1;
    offer.supported_video_codecs = codecs;
    IHS_Buffer payload = IHS_BUFFER_INIT(64, 1024);
    IHS_BufferAppendMessage(&payload, (const ProtobufCMessage *) &offer);
    IHS_SessionPacketHeader header = {0};
    IHS_SessionChannelControlOnNegotiation(IHS_SessionChannelFor(session, IHS_SessionChannelIdControl),
                                           k_EStreamControlNegotiationInit, &payload, &header);
    IHS_BufferClear(&payload, true);

    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(64);
    for (IHS_QueueItem *item = IHS_QueuePoll(session->sendQueue); item != NULL;
         item = IHS_QueuePoll(session->sendQueue)) {
        QueuedPacket *queued = (QueuedPacket *) item;
        assert(IHS_SessionPacketsWindowAdd(window, &queued->packet));
        IHS_SessionPacketClear(&queued->packet, true);
        IHS_QueueItemFree(item);
    }
    IHS_SessionFrame frame;
    memset(&frame, 0, sizeof(frame));
    IHS_BufferInit(&frame.body, 64, 1024 * 1024);
    assert(IHS_SessionPacketsWindowPoll(window, &frame));
    assert(*IHS_BufferPointer(&frame.body) == k_EStreamControlNegotiationSetConfig);
    IHS_BufferOffsetBy(&frame.body, 1);
    IHS_Buffer plain = IHS_BUFFER_INIT(64, 1024 * 1024);
    assert(IHS_SessionFrameDecrypt(session, &frame.body, &plain, 0, NULL) == IHS_SessionFrameDecryptOK);
    CNegotiationSetConfigMsg *answer = IHS_UNPACK_BUFFER(cnegotiation_set_config_msg__unpack, &plain);
    assert(answer != NULL && answer->config->n_available_video_modes_obsolete == 1);

    IHS_BufferClear(&plain, true);
    IHS_BufferClear(&frame.body, true);
    IHS_SessionPacketsWindowDestroy(window);
    IHS_SessionDestroy(session);
    return answer;
}

/** What the host works with; `limit` is the size in the client config, which is 0 unless the application sets one */
static void AssertLimits(const IHS_SessionConfig *wanted, uint32_t width, uint32_t height, uint32_t limitX,
                         uint32_t limitY, uint32_t rate, uint32_t rateBase, int32_t bitrate, int32_t burst) {
    CNegotiationSetConfigMsg *answer = Negotiate(wanted);
    const CStreamVideoMode *mode = answer->config->available_video_modes_obsolete[0];
    const CStreamingClientConfig *config = answer->streaming_client_config;
    const CStreamingClientCaps *caps = answer->streaming_client_caps;
    assert(mode->width == width && mode->height == height);
    assert(mode->refresh_rate_numerator == rate && mode->refresh_rate_denominator == rateBase);
    assert(config->desired_resolution_x == limitX && config->desired_resolution_y == limitY);
    assert(config->desired_framerate_numerator == rate && config->desired_framerate_denominator == rateBase);
    assert(config->desired_bitrate_kbps == bitrate);
    assert(caps->maximum_decode_bitrate_kbps == bitrate && caps->maximum_burst_bitrate_kbps == burst);
    cnegotiation_set_config_msg__free_unpacked(answer, NULL);
}

/**
 * Current Steam offers H.264 alone, whatever it can encode. It streams HEVC if the client enables it and has it in the
 * list of codecs it supports, and doesn't look at supports_video_hevc_OBSOLETE any more.
 */
static void AssertCodecs(const IHS_SessionConfig *wanted, bool hevc) {
    CNegotiationSetConfigMsg *answer = Negotiate(wanted);
    const CStreamingClientCaps *caps = answer->streaming_client_caps;
    assert(answer->config->selected_video_codec == k_EStreamVideoCodecH264);
    assert(answer->streaming_client_config->enable_video_hevc == hevc && caps->supports_video_hevc_obsolete == hevc);
    assert(caps->n_supported_video_codecs == (hevc ? 2 : 1));
    assert(caps->supported_video_codecs[0] == k_EStreamVideoCodecH264);
    assert(!hevc || caps->supported_video_codecs[1] == k_EStreamVideoCodecHEVC);
    cnegotiation_set_config_msg__free_unpacked(answer, NULL);
}

int main(void) {
    IHS_Init();
    const IHS_SessionConfig untouched = {0};
    AssertLimits(NULL, 1920, 1080, 0, 0, 5994, 100, 30000, 90000);
    AssertLimits(&untouched, 1920, 1080, 0, 0, 5994, 100, 30000, 90000);

    const IHS_SessionConfig uhd120 = {
            .maxWidth = 3840, .maxHeight = 2160, .maxFramerate = 120, .maxBitrateKbps = 150000
    };
    AssertLimits(&uhd120, 3840, 2160, 3840, 2160, 120, 1, 150000, 450000);

    // Each limit works alone, and half a size counts as none
    const IHS_SessionConfig slow = {.maxWidth = 3840, .maxFramerate = 30};
    AssertLimits(&slow, 1920, 1080, 0, 0, 30, 1, 30000, 90000);

    // The fields are signed, so the largest values must not turn negative
    const IHS_SessionConfig huge = {
            .maxWidth = UINT32_MAX, .maxHeight = UINT32_MAX, .maxFramerate = UINT32_MAX, .maxBitrateKbps = UINT32_MAX
    };
    AssertLimits(&huge, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, 1, INT32_MAX / 3,
                 INT32_MAX / 3 * 3);

    const IHS_SessionConfig hevc = {.enableHevc = true};
    AssertCodecs(NULL, false);
    AssertCodecs(&untouched, false);
    AssertCodecs(&hevc, true);
    IHS_Quit();
    return 0;
}
