/*
 * Copyright (c) 2026 University of Siena
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met: redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer;
 * redistributions in binary form must reproduce the above copyright
 * notice, this list of conditions and the following disclaimer in the
 * documentation and/or other materials provided with the distribution;
 * neither the name of the copyright holders nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * author: Mirco Mannino
 */

#ifndef __IAS_PAGEWALKER_CACHE__
#define __IAS_PAGEWALKER_CACHE__

#include <unordered_map>
#include <list>
#include <vector>
#include <iostream>

#include "base/types.hh"
#include "mem/ias_unit/cache_lru.hh"

namespace gem5 {

class IASPagewalkerCache {
private:
    const uint64_t block_size = 8;
    IASCacheLRU* cache;

public:
    IASPagewalkerCache() = delete;
    IASPagewalkerCache(const uint64_t size_B, const uint64_t associativity_) {
        cache = new IASCacheLRU(size_B, block_size, associativity_, true);
    }

    bool lookup(const Addr ppn, bool doInsert=false) {
        return cache->lookup(ppn, doInsert);
    }
};

}   // namespace gem5

#endif  //__IAS_PAGEWALKER_CACHE__