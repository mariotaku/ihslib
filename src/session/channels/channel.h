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


#include "ihslib/session.h"
#include "session/packet.h"
#include "session/frame.h"

typedef struct IHS_SessionChannel IHS_SessionChannel;

typedef enum IHS_SessionChannelType {
    IHS_SessionChannelTypeDiscovery = IHS_SessionChannelIdDiscovery,
    IHS_SessionChannelTypeControl = IHS_SessionChannelIdControl,
    IHS_SessionChannelTypeStats = IHS_SessionChannelIdStats,
    IHS_SessionChannelTypeDataAudio,
    IHS_SessionChannelTypeDataVideo,
    IHS_SessionChannelTypeDataMicrophone,
} IHS_SessionChannelType;

typedef struct IHS_SessionChannelClass {
    void (*init)(IHS_SessionChannel *channel, const void *config);

    void (*deinit)(IHS_SessionChannel *channel);

    void (*received)(IHS_SessionChannel *channel, IHS_SessionPacket *packet);

    void (*stopped)(IHS_SessionChannel *channel);

    size_t instanceSize;
} IHS_SessionChannelClass;

struct IHS_SessionChannel {
    const IHS_SessionChannelClass *cls;
    IHS_SessionChannelType type;
    IHS_SessionChannelId id;
    IHS_Session *session;
    uint16_t nextPacketId;
};

/**
 * Create a channel
 * @param cls Channel class
 * @param session Session of the channel
 * @param type Channel type
 * @param id Channel id
 * @param config
 * @return Channel instance
 */
IHS_SessionChannel *IHS_SessionChannelCreate(const IHS_SessionChannelClass *cls, IHS_Session *session,
                                             IHS_SessionChannelType type, IHS_SessionChannelId id, const void *config);

/**
 * Ask the channel to end processing data. For threaded channels, it should break runner loop.
 * @param channel
 */
void IHS_SessionChannelStop(IHS_SessionChannel *channel);

/**
 * Release all resources and free the channel. It must be stopped before destroying.
 * @param channel
 */
void IHS_SessionChannelDestroy(IHS_SessionChannel *channel);

IHS_SessionChannel *IHS_SessionChannelFor(IHS_Session *session, IHS_SessionChannelId channelId);

IHS_SessionChannel *IHS_SessionChannelForType(IHS_Session *session, IHS_SessionChannelType channelType);

void IHS_SessionChannelAdd(IHS_Session *session, IHS_SessionChannel *channel);

void IHS_SessionChannelRemove(IHS_Session *session, IHS_SessionChannelId channelId);

void IHS_SessionChannelReceivedPacket(IHS_SessionChannel *channel, IHS_SessionPacket *packet);

void IHS_SessionChannelReceivedPacketNoop(IHS_SessionChannel *channel, IHS_SessionPacket *packet);

uint16_t IHS_SessionChannelNextPacketId(IHS_SessionChannel *channel);

void IHS_SessionChannelInitializePacketHeader(IHS_SessionChannel *channel, IHS_SessionPacketHeader *header,
                                              IHS_SessionPacketType type, bool hasCrc, int32_t packetId);

bool IHS_SessionChannelInitializePacket(IHS_SessionChannel *channel, IHS_SessionPacket *packet,
                                        IHS_SessionPacketType type, bool hasCrc, int32_t packetId);

bool IHS_SessionChannelInitializeFrame(IHS_SessionChannel *channel, IHS_SessionFrame *frame,
                                       IHS_SessionPacketType type, bool hasCrc, int32_t packetId);


bool IHS_SessionChannelQueuePacket(IHS_SessionChannel *channel, IHS_SessionPacket *packet, bool enableRetransmit);

bool IHS_SessionChannelQueueFrame(IHS_SessionChannel *channel, IHS_SessionFrame *frame, bool enableRetransmit);

/**
 * Acknowledge every packet of the channel up to this one.
 * @param timestamp Send timestamp of the peer's newest packet, plus the time passed since it arrived
 */
void IHS_SessionChannelPacketAck(IHS_SessionChannel *channel, int32_t packetId, uint32_t timestamp);
