/*
* Copyright (c) 2023 University of Siena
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

#ifndef __IAS_MEMSTATE__
#define __IAS_MEMSTATE__

#include <iostream>
#include <set>
#include <list>
#include <algorithm>

#include "base/types.hh"

namespace gem5 {

class MemoryState
{
private:
    uint64_t pageShift;
    uint64_t pageSize;
    uint64_t size;
    std::set<Addr> memory;
    std::set<Addr> freePages;
    std::list<Addr> lruList;

public:
    MemoryState(const uint64_t start_addr, uint64_t size_, const uint64_t pageShift_) : 
        pageShift(pageShift_), pageSize(1UL << pageShift_), size(size_) {
            const Addr start_page_num = start_addr >> pageShift;
            for (Addr page_addr = start_page_num; page_addr < (start_page_num + (size / pageSize)); page_addr ++) {
                freePages.insert(page_addr);
            }
        }

    void
    updateState(const Addr addr, bool &pageFault, bool &is_oom, 
        float &memUsage)
    {
        pageFault = false;
        const Addr page_number = addr >> pageShift;
        if (memory.find(page_number) == memory.end()) {
            insert(addr);
            pageFault = true;
        }
        updateLRU(addr);
        is_oom = isOOM();
        memUsage = getMemUsage();
    }

    void insert(const Addr addr)
    {
        const uint64_t page = addr >> pageShift;
        if (memory.find(page) == memory.end()) {
            // Add page to memory
            memory.insert(page);
            // Remove page from free pages
            if(freePages.find(page) != freePages.end())
                freePages.erase(freePages.find(page));
        }
        updateLRU(addr);
    }

    void remove(const Addr addr)
    {
        const uint64_t page = addr >> pageShift;
        if (memory.find(page) != memory.end()) {
            // Remove page from memory
            memory.erase(memory.find(page));
            // Add page to free pages
            freePages.insert(page);
        }
        // Remove from LRU list
        lruList.erase(std::find(lruList.begin(), lruList.end(), page));
    }

    void updateLRU(const Addr addr)
    {
        const uint64_t page = addr >> pageShift;
        // Find page in the LRU list
        auto iter = std::find(lruList.begin(), lruList.end(), page);
        // Update LRU list
        if (iter != lruList.end()) {
            lruList.erase(iter); // Remove old reference if it was in the list
        }
        // std::cerr << this << " lru list size: " << lruList.size() << "\n";
        lruList.push_front(page);
    }

    Addr getLRUPage() {
        assert(lruList.size());
        return lruList.back();
    }

    Addr getFreePageNumber() {
        auto free_page_num_iter = freePages.begin();
        const Addr free_page_num = *free_page_num_iter;
        freePages.erase(free_page_num_iter);
        return free_page_num;
    }

    uint64_t getNumberFreePages()
    {
        return freePages.size();
    }

    bool
    isOOM() {
        const uint64_t currentSize = memory.size() * pageSize;
        return (currentSize > size);
    }

    float
    getMemUsage() {
        const uint64_t currentSize = memory.size() * pageSize;
        return float(currentSize) / float(size) * 100;
    }

    uint64_t
    getNumFreePages() {
        return freePages.size();
    }
};

}

#endif  //__IAS_MEMSTATE__