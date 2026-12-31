/*
 *  _____  _   _  _____  _  _  _
 * |_   _|| | | |/  ___|| |(_)| |     Steam
 *   | |  | |_| |\ `--. | | _ | |__     In-Home
 *   | |  |  _  | `--. \| || || '_ \      Streaming
 *  _| |_ | | | |/\__/ /| || || |_) |       Library
 *  \___/ \_| |_/\____/ |_||_||_.__/
 *
 * Copyright (c) 2024 Mariotaku <https://github.com/mariotaku>.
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

#include "session/channels/ch_control.h"
#include "session/session_pri.h"
#include "protobuf/pb_utils.h"

static bool TouchEnabled(IHS_Session *session);

static bool SendTouchUp(IHS_Session *session, uint32_t timestamp, uint64_t fingerId, float x, float y, bool canceled);

bool IHS_SessionIsTouchSupported(IHS_Session *session) {
    return session->state.touchInput;
}

bool IHS_SessionSendTouchDown(IHS_Session *session, uint32_t timestamp, uint64_t fingerId, float x, float y) {
    if (!TouchEnabled(session)) return false;
    CInputTouchFingerDownMsg message = CINPUT_TOUCH_FINGER_DOWN_MSG__INIT;
    PROTOBUF_C_SET_VALUE(message, input_mark,
                         IHS_SessionInputMarkNext(&session->inputMarks, timestamp));
    PROTOBUF_C_SET_VALUE(message, fingerid, fingerId);
    PROTOBUF_C_SET_VALUE(message, x_normalized, x);
    PROTOBUF_C_SET_VALUE(message, y_normalized, y);
    return IHS_SessionSendControlMessage(session, k_EStreamControlInputTouchFingerDown,
                                         (const ProtobufCMessage *) &message);
}

bool IHS_SessionSendTouchUp(IHS_Session *session, uint32_t timestamp, uint64_t fingerId, float x, float y) {
    return SendTouchUp(session, timestamp, fingerId, x, y, false);
}

bool IHS_SessionSendTouchCancel(IHS_Session *session, uint32_t timestamp, uint64_t fingerId, float x, float y) {
    return SendTouchUp(session, timestamp, fingerId, x, y, true);
}

bool IHS_SessionSendTouchMotion(IHS_Session *session, uint32_t timestamp, uint64_t fingerId, float x, float y) {
    if (!TouchEnabled(session)) return false;
    CInputTouchFingerMotionMsg message = CINPUT_TOUCH_FINGER_MOTION_MSG__INIT;
    PROTOBUF_C_SET_VALUE(message, input_mark,
                         IHS_SessionInputMarkNext(&session->inputMarks, timestamp));
    PROTOBUF_C_SET_VALUE(message, fingerid, fingerId);
    PROTOBUF_C_SET_VALUE(message, x_normalized, x);
    PROTOBUF_C_SET_VALUE(message, y_normalized, y);
    return IHS_SessionSendControlMessage(session, k_EStreamControlInputTouchFingerMotion,
                                         (const ProtobufCMessage *) &message);
}

/**
 * SendTouchFingerDown @ 0x1f8b9c and the others only check that input is enabled, and leave it to their caller not to
 * send touches to a host that doesn't take them. Here an application learns it from the return value, too.
 */
static bool TouchEnabled(IHS_Session *session) {
    return IHS_SessionInputEnabled(session) && session->state.touchInput;
}

static bool SendTouchUp(IHS_Session *session, uint32_t timestamp, uint64_t fingerId, float x, float y, bool canceled) {
    if (!TouchEnabled(session)) return false;
    CInputTouchFingerUpMsg message = CINPUT_TOUCH_FINGER_UP_MSG__INIT;
    PROTOBUF_C_SET_VALUE(message, input_mark,
                         IHS_SessionInputMarkNext(&session->inputMarks, timestamp));
    PROTOBUF_C_SET_VALUE(message, fingerid, fingerId);
    PROTOBUF_C_SET_VALUE(message, x_normalized, x);
    PROTOBUF_C_SET_VALUE(message, y_normalized, y);
    // Always present, as in the newer client. The older one doesn't know the field.
    PROTOBUF_C_SET_VALUE(message, canceled, canceled);
    return IHS_SessionSendControlMessage(session, k_EStreamControlInputTouchFingerUp,
                                         (const ProtobufCMessage *) &message);
}
