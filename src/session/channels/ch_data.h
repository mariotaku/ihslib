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

#pragma once

#include "channel.h"
#include "protobuf/remoteplay.pb-c.h"
#include "session/frame.h"
#include "session/window.h"
#include "ihs_thread.h"

typedef struct IHS_SessionDataFrameHeader {
    uint16_t id;
    uint32_t timestamp;
    uint16_t inputMark;
    uint32_t inputRecvTimestamp;
    /*
     * Not on the wire — filled in by ReceivedFrame for the frame statistics, which need the send
     * and receive instants RecordFrameReceived @ 0x1faac4 records as events 12 and 13, plus the
     * input mark ring entry it resolves through FinishInputMark @ 0x1fb364 (events 0 and 1).
     */
    uint32_t sendTimestamp;
    uint32_t recvTimestamp;
    /**
     * Subtract it from the times the host took (timestamp, inputRecvTimestamp and sendTimestamp) to compare them with
     * ours. OnDataPacket @ 0x1ff804 does that for all of them right away. Here they stay as they are, as differences
     * between them must not change when the offset does.
     */
    uint32_t hostClockOffset;
    bool hasInputMark;
    uint32_t inputEventTimestamp;
    uint32_t inputSendTimestamp;
} IHS_SessionDataFrameHeader;

typedef struct IHS_SessionChannelData {
    IHS_SessionChannel base;
    IHS_SessionPacketsWindow *window;
    IHS_Mutex *windowLock;
    IHS_Cond *windowCond;

    IHS_Thread *worker;
    /** Guarded by windowLock */
    bool interrupted;

    uint32_t lastPacketTimestamp;
} IHS_SessionChannelData;

typedef struct IHS_SessionChannelDataClass {
    IHS_SessionChannelClass base;

    bool (*start)(struct IHS_SessionChannel *channel);

    void (*dataFrame)(struct IHS_SessionChannel *channel, const IHS_SessionDataFrameHeader *header, IHS_Buffer *body);

    void (*stop)(struct IHS_SessionChannel *channel);
} IHS_SessionChannelDataClass;

#define IHS_SESSION_DATA_FRAME_HEADER_SIZE 12

/**
 * Largest frame a data channel accepts, which bounds what a host can make us allocate. Applies to each piece the host
 * sends and to the video frame assembled from them, because a keyframe can come as a single piece.
 */
#define IHS_SESSION_DATA_FRAME_MAX_SIZE (8 * 1024 * 1024)

IHS_SessionChannel *IHS_SessionChannelDataCreate(const IHS_SessionChannelDataClass *cls, IHS_Session *session,
                                                 IHS_SessionChannelType type, IHS_SessionChannelId id,
                                                 const void *config);


void IHS_SessionChannelDataInit(IHS_SessionChannel *channel, uint16_t windowCapacity);

void IHS_SessionChannelDataDeinit(IHS_SessionChannel *channel);

void IHS_SessionChannelDataReceived(IHS_SessionChannel *channel, IHS_SessionPacket *packet);

void IHS_SessionChannelDataLost(IHS_SessionChannel *channel);

void IHS_SessionChannelDataStopped(IHS_SessionChannel *channel);

size_t IHS_SessionChannelDataFrameHeaderParse(IHS_SessionDataFrameHeader *header, const IHS_Buffer *data);
