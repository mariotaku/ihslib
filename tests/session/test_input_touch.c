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
 * Touch input has to be agreed on: the host offers it, the client accepts, and the host's answer to that is final. An
 * application must be able to tell the result, and touches must only go to a host that takes them.
 */

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "session/window.h"
#include "session/frame.h"
#include "session/session_pri.h"
#include "session/channels/channel.h"
#include "session/channels/ch_control.h"
#include "protobuf/remoteplay.pb-c.h"
#include "protobuf/pb_utils.h"
#include "ihslib/input.h"
#include "ihs_buffer_ext.h"
#include "ihs_queue.h"

#include "test_session.h"

/** Mirrors the definition in session.c; IHS_QueueItem is deliberately owner-defined. */
typedef struct IHS_QueueItem {
    IHS_SessionPacket packet;
    bool retransmit;
} QueuedPacket;

/** A flag in a protobuf message, which can also be missing */
typedef enum Flag {
    Missing, No, Yes
} Flag;

/** What the application was told when it was connected */
static Flag supportedOnConnected;

static uint64_t expectedSequence;

static void OnConnected(IHS_Session *session, void *context) {
    (void) context;
    supportedOnConnected = IHS_SessionIsTouchSupported(session) ? Yes : No;
}

static const IHS_StreamSessionCallbacks Callbacks = {.connected = OnConnected};

/** Take the next control message off the send queue, which must be of this type. Clear the result with IHS_BufferClear */
static IHS_Buffer Take(IHS_Session *session, EStreamControlMessage type) {
    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(64);
    IHS_SessionFrame frame;
    memset(&frame, 0, sizeof(frame));
    IHS_BufferInit(&frame.body, 64, 1024 * 1024);
    // A large message is more than one packet
    do {
        IHS_QueueItem *item = IHS_QueuePoll(session->sendQueue);
        assert(item != NULL);
        assert(IHS_SessionPacketsWindowAdd(window, &((QueuedPacket *) item)->packet));
        IHS_SessionPacketClear(&((QueuedPacket *) item)->packet, true);
        IHS_QueueItemFree(item);
    } while (!IHS_SessionPacketsWindowPoll(window, &frame));
    assert(frame.header.type == IHS_SessionPacketTypeReliable || frame.header.type == IHS_SessionPacketTypeReliableFrag);
    assert(*IHS_BufferPointer(&frame.body) == type);
    IHS_BufferOffsetBy(&frame.body, 1);
    IHS_Buffer plain = IHS_BUFFER_INIT(64, 1024 * 1024);
    uint64_t sequence;
    assert(IHS_SessionFrameDecrypt(session, &frame.body, &plain, expectedSequence, &sequence) ==
           IHS_SessionFrameDecryptOK);
    expectedSequence++;
    IHS_BufferClear(&frame.body, true);
    IHS_SessionPacketsWindowDestroy(window);
    return plain;
}

static void Receive(IHS_Session *session, EStreamControlMessage type, const ProtobufCMessage *message) {
    IHS_Buffer payload = IHS_BUFFER_INIT(64, 1024);
    IHS_BufferAppendMessage(&payload, message);
    IHS_SessionPacketHeader header = {0};
    IHS_SessionChannelControlOnNegotiation(IHS_SessionChannelFor(session, IHS_SessionChannelIdControl), type, &payload,
                                           &header);
    IHS_BufferClear(&payload, true);
}

/** Connect to a host that offers touch input or doesn't, and then answers with this in its config */
static IHS_Session *Connect(Flag offer, Flag answer) {
    IHS_Session *session = IHS_TestSessionCreate();
    IHS_SessionSetSessionCallbacks(session, &Callbacks, NULL);
    session->state.connectionState = IHS_SessionConnectionStateNegotiating;
    supportedOnConnected = Missing;
    expectedSequence = 0;
    assert(!IHS_SessionIsTouchSupported(session));

    CNegotiationInitMsg init = CNEGOTIATION_INIT_MSG__INIT;
    init.has_supports_touch_input = offer != Missing;
    init.supports_touch_input = offer == Yes;
    Receive(session, k_EStreamControlNegotiationInit, (const ProtobufCMessage *) &init);

    IHS_Buffer plain = Take(session, k_EStreamControlNegotiationSetConfig);
    CNegotiationSetConfigMsg *ours = IHS_UNPACK_BUFFER(cnegotiation_set_config_msg__unpack, &plain);
    assert(ours != NULL);
    // Accepted if it's offered, and not mentioned otherwise
    assert(ours->config->has_enable_touch_input == (offer == Yes));
    assert(ours->config->enable_touch_input == (offer == Yes));
    cnegotiation_set_config_msg__free_unpacked(ours, NULL);
    IHS_BufferClear(&plain, true);
    // It's not settled yet
    assert(!IHS_SessionIsTouchSupported(session));

    CNegotiatedConfig config = CNEGOTIATED_CONFIG__INIT;
    config.has_enable_touch_input = answer != Missing;
    config.enable_touch_input = answer == Yes;
    CNegotiationSetConfigMsg theirs = CNEGOTIATION_SET_CONFIG_MSG__INIT;
    theirs.config = &config;
    Receive(session, k_EStreamControlNegotiationSetConfig, (const ProtobufCMessage *) &theirs);
    plain = Take(session, k_EStreamControlNegotiationComplete);
    IHS_BufferClear(&plain, true);
    assert(session->state.connectionState == IHS_SessionConnectionStateConnected);
    return session;
}

static void AssertNothingSent(IHS_Session *session) {
    assert(!IHS_SessionSendTouchDown(session, 1, 7, 0.5f, 0.5f));
    assert(!IHS_SessionSendTouchMotion(session, 1, 7, 0.5f, 0.5f));
    assert(!IHS_SessionSendTouchUp(session, 1, 7, 0.5f, 0.5f));
    assert(!IHS_SessionSendTouchCancel(session, 1, 7, 0.5f, 0.5f));
    assert(IHS_QueueIsEmpty(session->sendQueue));
}

/** The host's answer decides, whatever it offered before */
static void TestNegotiation(void) {
    const struct {
        Flag offer, answer;
    } cases[] = {{Missing, Missing}, {No, No}, {Yes, Missing}, {Yes, No}, {Yes, Yes}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const bool supported = cases[i].answer == Yes;
        IHS_Session *session = Connect(cases[i].offer, cases[i].answer);
        assert(supportedOnConnected == (supported ? Yes : No));
        assert(IHS_SessionIsTouchSupported(session) == supported);
        if (!supported) {
            AssertNothingSent(session);
            // The mouse is what's left
            assert(IHS_SessionSendMouseDown(session, 1, IHS_MOUSE_BUTTON_LEFT));
            IHS_Buffer plain = Take(session, k_EStreamControlInputMouseDown);
            IHS_BufferClear(&plain, true);
        }
        IHS_SessionDestroy(session);
    }
}

static void AssertUp(IHS_Session *session, uint32_t mark, uint64_t fingerId, float x, float y, bool canceled) {
    IHS_Buffer plain = Take(session, k_EStreamControlInputTouchFingerUp);
    CInputTouchFingerUpMsg *up = IHS_UNPACK_BUFFER(cinput_touch_finger_up_msg__unpack, &plain);
    assert(up->has_input_mark && up->input_mark == mark);
    assert(up->has_fingerid && up->fingerid == fingerId);
    assert(up->has_x_normalized && up->x_normalized == x);
    assert(up->has_y_normalized && up->y_normalized == y);
    assert(up->has_canceled && up->canceled == canceled);
    cinput_touch_finger_up_msg__free_unpacked(up, NULL);
    IHS_BufferClear(&plain, true);
}

static void TestTouches(void) {
    IHS_Session *session = Connect(Yes, Yes);
    // SDL makes some ids from pointers, so they can take all 64 bits
    const uint64_t first = UINT64_MAX - 1, second = 0;

    assert(IHS_SessionSendTouchDown(session, 1, first, 0.25f, 0.75f));
    IHS_Buffer plain = Take(session, k_EStreamControlInputTouchFingerDown);
    CInputTouchFingerDownMsg *down = IHS_UNPACK_BUFFER(cinput_touch_finger_down_msg__unpack, &plain);
    assert(down->has_input_mark && down->input_mark == 1);
    assert(down->has_fingerid && down->fingerid == first);
    assert(down->has_x_normalized && down->x_normalized == 0.25f);
    assert(down->has_y_normalized && down->y_normalized == 0.75f);
    cinput_touch_finger_down_msg__free_unpacked(down, NULL);
    IHS_BufferClear(&plain, true);

    // Outside the picture. It isn't clamped, or the finger would be somewhere it is not.
    assert(IHS_SessionSendTouchMotion(session, 2, first, -0.5f, 1.5f));
    plain = Take(session, k_EStreamControlInputTouchFingerMotion);
    CInputTouchFingerMotionMsg *motion = IHS_UNPACK_BUFFER(cinput_touch_finger_motion_msg__unpack, &plain);
    assert(motion->has_input_mark && motion->input_mark == 2);
    assert(motion->has_fingerid && motion->fingerid == first);
    assert(motion->has_x_normalized && motion->x_normalized == -0.5f);
    assert(motion->has_y_normalized && motion->y_normalized == 1.5f);
    cinput_touch_finger_motion_msg__free_unpacked(motion, NULL);
    IHS_BufferClear(&plain, true);

    assert(IHS_SessionSendTouchUp(session, 3, first, 0.5f, 1.0f));
    AssertUp(session, 3, first, 0.5f, 1.0f, false);
    assert(IHS_SessionSendTouchCancel(session, 4, second, 0.0f, 0.125f));
    AssertUp(session, 4, second, 0.0f, 0.125f, true);

    // The host can disable all input later. That neither sends a message nor uses up a mark.
    session->state.streamingInput = false;
    assert(IHS_SessionIsTouchSupported(session));
    AssertNothingSent(session);
    session->state.streamingInput = true;
    assert(IHS_SessionSendTouchUp(session, 5, second, 0.0f, 0.0f));
    AssertUp(session, 5, second, 0.0f, 0.0f, false);
    assert(IHS_QueueIsEmpty(session->sendQueue));
    IHS_SessionDestroy(session);
}

int main(void) {
    IHS_Init();
    TestNegotiation();
    TestTouches();
    IHS_Quit();
    return 0;
}
