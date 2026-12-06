// SPDX-License-Identifier: GPL-2.0-or-later
#include "server/ClientProxy1_8.h"
#include "server/Server.h"
#include "barrier/AudioAdpcm.h"
#include "barrier/AudioChunk.h"
#include "barrier/ProtocolUtil.h"
#include "barrier/protocol_types.h"
#include <cstring>

void ClientProxy1_8::audioChunkSending(UInt8 mark, const char* data, size_t size)
{
    if (mark == kDataStart) {
        AudioFormat format;
        channels_ = AudioChunk::parseFormat(std::string(data, size), format) ? format.m_channels : 0;
    }
    if (mark == kDataChunk) {
        const auto block = audio_adpcm::encode(data, size, channels_);
        if (!block.empty()) {
            ProtocolUtil::writef(getStream(), kMsgDCompressedAudio, &block);
            return;
        }
    }
    ClientProxy1_7::audioChunkSending(mark, data, size);
}

bool ClientProxy1_8::parseMessage(const UInt8* code)
{
    if (std::memcmp(code, kMsgDExtendedDisplay, 4) != 0)
        return ClientProxy1_7::parseMessage(code);
    UInt32 windowId;
    std::string request;
    if (!ProtocolUtil::readf(getStream(), kMsgDExtendedDisplay + 4, &windowId, &request) ||
        request.empty() || request.size() > 128) return false;
    const auto reply = getServer()->extendedDisplayRequest(this, windowId, request);
    if (!reply.empty()) ProtocolUtil::writef(getStream(), kMsgDExtendedDisplay, windowId, &reply);
    return true;
}
