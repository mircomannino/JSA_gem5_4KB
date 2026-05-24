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

#ifndef __IAS_CACHE_LRU__
#define __IAS_CACHE_LRU__


#include <unordered_map>
#include <vector>
#include <list>
#include <cmath>

using Addr = uint64_t;

class Set
{
private:
    uint64_t size; // N. ways
    std::list<Addr> tags;
    std::unordered_map<Addr, Addr> data;
    std::unordered_map<Addr, std::list<Addr>::iterator> lruManager;

public:
    Set(const uint64_t size_) : size(size_) { assert(size); }

    // Return true if it hits, false if it misses
    bool lookup(const Addr tag, Addr &out_data, bool doInsert=false, bool *isEviction=nullptr)
    {
        if (isEviction)
            *isEviction = false;
        bool hit;
        if (lruManager.find(tag) == lruManager.end()) {
            hit = false;
            if (tags.size() == size && doInsert) {
                // Cache is full. Evict LRU
                Addr last = tags.back();
                tags.pop_back();
                lruManager.erase(last);
                data.erase(last);
                if (isEviction) {
                    *isEviction = true;
                }
            }
        } else {
            hit = true;
            tags.erase(lruManager[tag]);
            out_data = data[tag];
            // Update references
            tags.push_front(tag);
            lruManager[tag] = tags.begin();
        }

        if (!hit && doInsert) {
            Addr noData = 0x0;
            insert(tag, noData);
        }

        return hit;
    }

    // Lookup without returning data value
    bool lookup(const Addr tag, bool doInsert=false, bool *isEviction=nullptr)
    {
        Addr noData = 0x0;
        return lookup(tag, noData, doInsert, isEviction);
    }

    void insert(const Addr tag, Addr new_data, bool *isEviction=nullptr, uint64_t* evictedData=nullptr)
    {
        Addr old_data;
        const bool hit = lookup(tag, old_data, false);

        if (isEviction)
            *isEviction = false;

        if (hit) {
            // assert(new_data == old_data);
        } else {
            // Remove LRU block if it is full
            if (tags.size() == size) {
                Addr last = tags.back();
                if (isEviction)
                    *isEviction = true;
                if (evictedData)
                    *evictedData = (uint64_t)data[last];
                tags.pop_back();
                lruManager.erase(last);
                data.erase(last);
            }
            // Insert new data and update reference
            tags.push_front(tag);
            lruManager[tag] = tags.begin();
            data[tag] = new_data;
        }

        // assert(lookup(tag, old_data));
    }

    void remove(const Addr tag)
    {
        const bool hit = lookup(tag, false);
        if (hit) {
            auto tag_iter = std::find(tags.begin(), tags.end(), tag);
            // assert(tag_iter != tags.end());
            tags.erase(tag_iter);
            lruManager.erase(*tag_iter);
            data.erase(*tag_iter);
        }
    }

    void print() {
        std::cerr << "\tTag\tdata\n";
        for (auto tag : tags) {
            std::cerr << std::hex;
            std::cerr << "\t0x" << tag << "\t0x" << data[tag] << std::endl;
            std::cerr << std::dec;
        }
    }
};

class IASCacheLRU
{
private:
    uint64_t size;
    uint64_t block_size;
    uint64_t n_ways;
    uint64_t n_sets;
    std::vector<Set*> sets;

    uint64_t set_bits;
    uint64_t tag_bits;
    uint64_t off_bits;

    bool ignore_offset; // Used to get all data from cache (e.g., TLB)

    struct CacheInfo
    {
        Addr block_offset;
        Addr set_address;
        Addr tag;
    };
    CacheInfo getCacheInfo(const Addr addr) {
        CacheInfo cache_info;
        cache_info.block_offset = addr % block_size;
        cache_info.set_address  = (addr >> off_bits) % n_sets;
        cache_info.tag = (addr >> off_bits) / n_sets;
        return cache_info;
    }

public:
    IASCacheLRU(const uint64_t size, const uint64_t block_size, const uint64_t n_ways, const bool ignore_offset_) :
                size(size), block_size(block_size), n_ways(n_ways), ignore_offset(ignore_offset_)
    {
        assert(size);
        assert(n_ways);

        n_sets = size / (n_ways * block_size);
        for (size_t i = 0; i < n_sets; i++) {
            sets.push_back(new Set(n_ways));
        }

        if (ignore_offset) {
            off_bits = 0;
        } else {
            off_bits = log2(block_size);
        }
        set_bits = log2(n_sets);
        tag_bits = 64 - off_bits - set_bits;

        std::cerr << "[INFO]:\tn. sets: " << n_sets << ", n. ways: " << n_ways << "\n";
    }


    bool lookup(const Addr addr, Addr &out_data, bool doInsert=false, bool* isEviction=nullptr) {
        CacheInfo cache_info = getCacheInfo(addr);
        // std::cerr << std::hex;
        // std::cerr << "Lookup cache (addr: 0x" << addr << "): ";
        // std::cerr << "block_offset: 0x" << cache_info.block_offset;
        // std::cerr << ", set address: 0x" << cache_info.set_address;
        // std::cerr << ", tag: 0x" << cache_info.tag << "\n";

        bool hit = sets[cache_info.set_address]->lookup(cache_info.tag, out_data, doInsert, isEviction);

        // if (hit)
        //     std::cerr << "\t[HIT]\n";
        // else
        //     std::cerr << "\t[MISS]\n";
        // std::cerr << std::dec;
        
        return hit;
    }

    bool lookup(const Addr addr, bool doInsert=false, bool *isEviction=nullptr) {
        CacheInfo cache_info = getCacheInfo(addr);
        // std::cerr << std::hex;
        // std::cerr << "Lookup cache (addr: 0x" << addr << "): ";
        // std::cerr << "block_offset: 0x" << cache_info.block_offset;
        // std::cerr << ", set address: 0x" << cache_info.set_address;
        // std::cerr << ", tag: 0x" << cache_info.tag;

        bool hit = sets[cache_info.set_address]->lookup(cache_info.tag, doInsert, isEviction);

        // if (hit)
        //     std::cerr << "\t[HIT]\n";
        // else
        //     std::cerr << "\t[MISS]\n";
        // std::cerr << std::dec;
    
        return hit;
    }


    void insert(const Addr addr, const uint64_t data, bool *isEviction=nullptr,
                uint64_t* evictedData=nullptr)
    {
        CacheInfo cache_info = getCacheInfo(addr);
        // std::cerr << std::hex;
        // std::cerr << "Inserting data in cache (addr: 0x" << addr << "): ";
        // std::cerr << "block_offset: 0x" << cache_info.block_offset;
        // std::cerr << ", set address: 0x" << cache_info.set_address;
        // std::cerr << ", tag: 0x" << cache_info.tag << "\n";
        // std::cerr << std::dec;

        sets[cache_info.set_address]->insert(cache_info.tag, data, isEviction, evictedData);
    }

    void remove(const Addr addr)
    {
        CacheInfo cache_info = getCacheInfo(addr);
        sets[cache_info.set_address]->remove(cache_info.tag);
    }

    void printSetup()
    {
        std::cout << "Cache setup:\n";
        std::cout << "\tSize: " << size << "\n";
        std::cout << "\tBlock size: " << block_size << "\n";
        std::cout << "\tN. sets: " << n_sets << "\n";
        std::cout << "\tN. ways: " << n_ways << "\n";
        std::cout << "\tBits for set index: " << set_bits << "\n";
        std::cout << "\tBits for tag: " << tag_bits << "\n\n";
    }

    void print()
    {
        std::cerr << "\nCache info\n";
        for (size_t i = 0; i < sets.size(); i++) { 
            std::cerr << "Set: " << i << "\n";
            sets[i]->print();
        }
        std::cerr << "------------------------------------------------------\n";
    }
    
};

#endif // __IAS_CACHE_LRU__ 