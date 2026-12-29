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

#include "frame.h"

#include <assert.h>

bool IHS_SessionFrameBodyInitialize(IHS_Buffer *body, bool hasCrc) {
    // Same maximum as the receiving side; frames larger than the MTU are fragmented when sent
    IHS_BufferInit(body, 2048, 1024 * 1024);

    // Reserve space for serialized header
    if (IHS_BufferFillMem(body, 0, 0, IHS_PACKET_HEADER_SIZE) == 0) {
        return false;
    }
    IHS_BufferOffsetBy(body, IHS_PACKET_HEADER_SIZE);
    assert(body->offset == IHS_PACKET_HEADER_SIZE);
    if (hasCrc && !IHS_BufferSetSuffixLength(body, 4)) {
        IHS_BufferClear(body, true);
        return false;
    }
    return true;
}

void IHS_SessionFrameClear(IHS_SessionFrame *frame, bool freeData) {
    IHS_BufferClear(&frame->body, freeData);
}