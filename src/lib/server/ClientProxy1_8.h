// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "server/ClientProxy1_7.h"

class ClientProxy1_8 : public ClientProxy1_7 {
public:
    using ClientProxy1_7::ClientProxy1_7;
    void audioChunkSending(UInt8 mark, const char* data, size_t size) override;
    bool parseMessage(const UInt8* code) override;
private:
    unsigned channels_ = 0;
};
