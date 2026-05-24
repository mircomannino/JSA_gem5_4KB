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

#ifndef __IAS_TRANSLATION_CACHE__
#define __IAS_TRANSLATION_CACHE__

#include <unordered_map>
#include <list>
#include <vector>
#include <iostream>

#include "base/types.hh"
#include "mem/ias_unit/cache_lru.hh"

namespace gem5 {

class IASTranslationCache
{
private:
    struct 
    {
        const uint32_t ipn2 = 9;
        const uint32_t ipn1 = 9;
        const uint32_t ipn0 = 9;
        const uint32_t offset = 12;
    } vAddr3Level;

    const uint64_t entry_size_B = 8;      // Size of each entry (Byte)
    const uint64_t block_size = 8;
    Addr pageShift;

    // Split Translation Caches
    IASCacheLRU* L1_entries;
    IASCacheLRU* L2_entries;

    uint64_t get_mask(const uint64_t len) { return (1 << len) - 1; }

public:
    IASTranslationCache() = delete;
    IASTranslationCache(const uint64_t size_, const uint64_t associativity_, const Addr pageShift_) :
        pageShift(pageShift_) {
        L1_entries = new IASCacheLRU(size_ * entry_size_B, block_size, associativity_, true); 
        L2_entries = new IASCacheLRU(size_ * entry_size_B, block_size, associativity_, true);
    }
    IASTranslationCache(const uint64_t size_L1, const uint64_t size_L2, 
                        const uint64_t associativity_, const Addr pageShift_) :
        pageShift(pageShift_) {
        L1_entries = new IASCacheLRU(size_L1 * entry_size_B, block_size, associativity_, true);
        L2_entries = new IASCacheLRU(size_L2 * entry_size_B, block_size, associativity_, true);
    }

    // Return true if hits, false if misses
    bool lookup(Addr vaddr, Addr &pte, uint32_t &memAccesses) {
        // Check if pageShift is valid
        // assert(pageShift);

        // Split caches lookup
        const Addr l1_search_path = 
            vaddr >> (vAddr3Level.offset + vAddr3Level.ipn0);
        const Addr l2_search_path = l1_search_path >> vAddr3Level.ipn1; 
        
        if (L1_entries->lookup(l1_search_path, pte)) {
            memAccesses = 1;
            return true;
        }

        if (L2_entries->lookup(l2_search_path, pte)) {
            memAccesses = 2;
            return true;
        }

        memAccesses = 3;
        return false;
    }

    bool lookup(Addr vaddr, uint32_t &memAccesses) {
        Addr noData;
        return lookup(vaddr, noData, memAccesses);
    }

    void insert(Addr vaddr, Addr pte) {
        Addr vaddrFields;
        vaddrFields = vaddr >> (vAddr3Level.offset + vAddr3Level.ipn0);
        L1_entries->insert(vaddrFields, pte);

        vaddrFields = vaddr >> 
            (vAddr3Level.offset + vAddr3Level.ipn0 + vAddr3Level.ipn1);
        L2_entries->insert(vaddrFields, pte);
    }
};

}   // namespace gem5

#endif  //__IAS_TRANSLATION_CACHE__