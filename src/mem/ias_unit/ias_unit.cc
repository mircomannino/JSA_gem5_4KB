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

#include "mem/dram_interface.hh"
#include "mem/ias_unit/ias_unit.hh"

#include "base/logging.hh"
#include "base/trace.hh"
#include "debug/IASUnit.hh"
#include "debug/IASUnitDBG.hh"
#include "debug/IASUnitPorts.hh"
#include "debug/IASUnitTrans.hh"
#include "debug/IASUnitMem.hh"
#include "debug/IASUnitHybridMem.hh"
#include "debug/IASUnitHybridMemVerbose.hh"
#include "debug/IASUnitHybridMemFLAT.hh"
#include "debug/IASUnitHybridMigrationThreshold.hh"
#include "debug/IASUnitHybridMigrationPending.hh"
#include "debug/IASUnitHybridMigrationSchedule.hh"
#include "debug/IASUnitHierarchy.hh"
#include "params/IASUnit.hh"

#include <algorithm>

namespace gem5 {

/***************************** CPUSidePort class ****************************/
AddrRangeList
IASUnit::CPUSidePort::getAddrRanges() const
{
    DPRINTF(IASUnitPorts, "getAddrRanges from CPU port\n");
    return owner->getAddrRanges(index);
}

Tick 
IASUnit::CPUSidePort::recvAtomic(PacketPtr pkt) 
{
    DPRINTF(IASUnitPorts, "recvAtomic from CPU port\n");
    // Update stats
    owner->updateStatsRecvRequest(pkt);
    return owner->sendAtomic(pkt);
}

void 
IASUnit::CPUSidePort::recvRespRetry() 
{ 
    DPRINTF(IASUnitPorts, "recvRespRetry from CPUSidePort. Response queue size: %d\n",
            owner->responseQueue.size());
    owner->forwardResponse();
}

void 
IASUnit::CPUSidePort::recvFunctional(PacketPtr pkt) 
{
    DPRINTF(IASUnitPorts, "Sending func. req. from CPUSidePort - id[%llu]\n",
        pkt->id);
    owner->sendRequest(pkt, false);
    // Update stats
    owner->updateStatsRecvRequest(pkt);
}

bool 
IASUnit::CPUSidePort::recvTimingReq(PacketPtr pkt) 
{
    DPRINTF(IASUnitPorts, "Received timing req. from CPUSidePort - id[%llu] - addr: %#x\n",
        pkt->id, pkt->getAddr());

    pkt->pushSenderState(new IASUnitSenderState(this));
    owner->scheduleRequest(pkt);
    // Update stats
    owner->updateStatsRecvRequest(pkt);

    // Check if migration counters need reset
    owner->checkMigrationReset();

    // Print a message every 100M instructions
    // if (owner->cpu->baseStats.numInsts.value() > owner->INSTRUCTION_LOG) {
    if (owner->curCycle() > owner->INSTRUCTION_LOG) {
        std::cerr << "[INFO]: " << owner->cpu->baseStats.numInsts.value() << " instructions. ";
        std::cerr << "requestsToSchedule: " << owner->requestsToSchedule.size() << ", "; 
        std::cerr << "requestQueue: " << owner->requestQueue.size() << ", "; 
        std::cerr << "responseQueue: " << owner->responseQueue.size() << ", ";
        std::cerr << "onGoingMigrations: " << owner->ongoingMigrationsAddr.size() << ", ";
        std::cerr << "Pending addresses: " << owner->pendingAddresses.size() << ", ";
        std::cerr << "MigrationQueue: " << owner->migrationQueue.size() << "\n";
        owner->INSTRUCTION_LOG += 1'000'000;
    }

    return true;
}

/***************************** MemSidePort class ****************************/
bool 
IASUnit::MemSidePort::recvTimingResp(PacketPtr pkt) {
    DPRINTF(IASUnitPorts, "Received timing response from MemSidePort - id[%llu] - addr %#x\n",
        pkt->id, pkt->getAddr());

    if (owner->onGoingDummy) {
        if (owner->handleDummyMigrationResponse(pkt)) {
            return true;
        }
    }

    owner->scheduleResponse(pkt);
    owner->stats.numResponses++;
    return true;
}

void 
IASUnit::MemSidePort::recvReqRetry() {
    DPRINTF(IASUnitPorts, "Try to send request againg. Request queue size: %d\n",
            owner->requestQueue.size());
    owner->forwardRequest();
}

void 
IASUnit::MemSidePort::recvRangeChange() {
    DPRINTF(IASUnitPorts, "Received range change\n"); 
    owner->sendRangeChange(index);
}

void
IASUnit::MemSidePort::recvTimingSnoopReq(PacketPtr pkt) { 
    std::cerr << "received snoop for addr " << std::hex << pkt->getAddr() << std::dec << "\n";
}


/******************************* IASUnit class *******************************/
IASUnit::IASUnit(const IASUnitParams &p)
  : ClockedObject(p), 
    latencyRequest(p.latency_request),
    latencyResponse(p.latency_response),
    latencyMemAccess(p.latency_mem_access),

    PKT_SIZE(p.pkt_size),
    BURST_SIZE(p.pkt_size),

    cacheL1I(p.cache_l1i),
    cacheL1D(p.cache_l1d),
    cacheL2(p.cache_l2),
    cacheL3(p.cache_l3),

    pageShift(p.page_shift),
    pageBytes(1UL << p.page_shift),

    use_tlb(p.use_tlb),
    itlb_lat(p.dtlb_lat), ITLB(new IASTLB(p.itlb_size,  p.itlb_assoc, p.page_shift)),
    dtlb_lat(p.dtlb_lat), DTLB(new IASTLB(p.dtlb_size,  p.dtlb_assoc, p.page_shift)),
    use_stlb(p.use_stlb),
    stlb_lat(p.stlb_lat), STLB(new IASTLB(p.stlb_size, p.stlb_assoc, p.page_shift)),

    use_tc(p.use_tc), tc_lat(p.tc_lat),
    tc(new IASTranslationCache(p.tc_size, p.tc_assoc, p.page_shift)),

    use_pwc(p.use_pwc), pwc_lat(p.pwc_lat),
    pwc(new IASPagewalkerCache(p.pwc_size, p.pwc_assoc)),

    use_hybrid_mem(p.use_hybrid_mem),
    migrationThreshold(p.migration_threshold),
    useAdaptiveMigrationThreshold(p.use_adaptive_migration_threshold),
    migrationResetPeriod(p.migration_reset_period),
    nextMigrationReset(p.migration_reset_period),  
    freeMigration(p.free_migration),
    secondMemoryAddress(p.second_memory_address),
    migrationTableSize((uint64_t)(p.migration_table_size / MIGRATION_TABLE_ENTRY_SIZE)),
    currentMigrationTableSize(0),

    tag_store_lat(p.tag_store_lat),
    tag_store_assoc(p.tag_store_assoc),
    page_counters_lat(p.page_counters_lat),
    migration_table_lat(p.migration_table_lat),
    os_rmap_lat(p.os_rmap_lat),
    MAX_ONGOING_MIGRATIONS((p.page_shift == 12) ? -1 : 1),

    memIntr_0(p.mem_intr_0),
    memIntr_1(p.mem_intr_1),
    memoryStateIntr_0(new MemoryState(0x0, p.phys_mem_size_0, p.page_shift)),
    memoryStateIntr_1(new MemoryState(p.second_memory_address, p.phys_mem_size_1, p.page_shift)),

    forwardRequestEvent([this]{ forwardRequest(); }, name()+".fwd_req"),
    forwardResponseEvent([this]{ forwardResponse(); }, name()+".fwd_resp"),
    stats(this)
{
    DPRINTF(IASUnit, "IASUnit object created\n");

    // Connect ports
    for (size_t i = 0; i < p.port_cpu_side_ports_connection_count; ++i)
        cpuPorts.push_back(new CPUSidePort(csprintf("%s-cpuport%u", 
            name(), i), this, i));
    for (size_t i = 0; i < p.port_mem_side_ports_connection_count; ++i)
        memPorts.push_back(new MemSidePort(csprintf("%s-memport%u", 
            name(), i), this, i));
    
    // Set migration policy
    if (p.hybrid_migration_policy == "all") {
        hybridMigrationPolicy = HybridMigrationPolicy::ALL;
    } else if (p.hybrid_migration_policy == "threshold" ) {
        hybridMigrationPolicy = HybridMigrationPolicy::THRESHOLD;
    } else if (p.hybrid_migration_policy == "rbl" ) {
        hybridMigrationPolicy = HybridMigrationPolicy::RBL;
    } else {
        panic("IASUnit::Invalid hybrid memory migration policy\n");
    }

    // Set hybrid memory organization
    if (p.hybrid_memory_organization == "hierarchy") {
        hybridMemoryOrganization = HybridMemoryOrganization::HIERARCHY;
        // Setup tagStore
        const uint64_t tag_store_size = (p.phys_mem_size_1 / pageBytes) * TAG_ENTRY_SIZE;
        std::cerr << "[INFO]: Tag Store size (B): " << tag_store_size << "\n";
        tagStore = new IASCacheLRU(tag_store_size, TAG_ENTRY_SIZE, tag_store_assoc, true);
    } else if (p.hybrid_memory_organization == "flat") {
        hybridMemoryOrganization = HybridMemoryOrganization::FLAT;
    } else if (p.hybrid_memory_organization == "devas") {
        hybridMemoryOrganization = HybridMemoryOrganization::DEVAS;
    } else {
        panic("IASUnit::Invalid hybrid memory organization\n");
    }

    std::cerr << "[INFO]: Max ongoing migration: " << MAX_ONGOING_MIGRATIONS << "\n";
    std::cerr << "[INFO]: Migration cycles: " << getMigrationLatencyCycles() << "\n";
    std::cerr << "[INFO]: Migration ticks: " << getMigrationLatencyTicks() << "\n";
}

IASUnit::~IASUnit() 
{
    delete ITLB;
    delete DTLB;
    delete STLB;
    delete tc;
    delete pwc;
}

Tick 
IASUnit::sendAtomic(PacketPtr pkt) 
{
    return memPorts[0]->sendAtomic(pkt);
}

bool 
IASUnit::sendRequest(PacketPtr pkt, bool timing)
{
    if (timing) {
        DPRINTF(IASUnitPorts, "sendRequest for address %#x\n", pkt->getAddr());
    }

    if (timing) {
        // Update pending requests
        const Addr addr = pkt->getAddr();
        Addr old_addr = addr;
        if (invertedMigrationTable.find(addr >> pageShift) != invertedMigrationTable.end()) {
            const Addr offset = addr & (pageBytes - 1);
            old_addr = (invertedMigrationTable[addr >> pageShift] << pageShift) | offset;
        }
        if (!pkt->needsResponse() && !(pkt->isRead())) {
            pendingAddresses.insert(old_addr);
            DPRINTF(IASUnitHybridMigrationPending, "Inserting %#x in pendingAddresses (pending: %d)\n", old_addr, pendingAddresses.size());
        }
        if (!memPorts[0]->sendTimingReq(pkt)) {
            requestQueue.push(pkt);
            // std::cerr << "[SendRequest] Pushed pkt into request queue. addr: 0x" << std::hex << pkt->getAddr() << std::dec << " " << curTick() << "\n"; 
            DPRINTF(IASUnitDBG, "sendRequest for address %#x, requestQueue: %d [FAIL] pending: %d\n", pkt->getAddr(), requestQueue.size(), pendingAddresses.size());
        } else {
            if (pkt->needsResponse() && !(pkt->isRead())) {
                pendingAddresses.insert(old_addr);
                DPRINTF(IASUnitHybridMigrationPending, "Inserting %#x in pendingAddresses (pending: %d)\n", old_addr, pendingAddresses.size());
            }
            stats.numRequests++;
            DPRINTF(IASUnitDBG, "sendRequest for address %#x, requestQueue: %d [DONE] pending: %d\n", pkt->getAddr(), requestQueue.size(), pendingAddresses.size());
        }
    } else {
        memPorts[0]->sendFunctional(pkt);
    }
    return true;
}

bool 
IASUnit::sendResponse(PacketPtr pkt)
{
    DPRINTF(IASUnitPorts, "sendResponse for address %#x\n", pkt->getAddr());
 
    IASUnitSenderState* senderState =
        dynamic_cast<IASUnitSenderState*>(pkt->popSenderState());
    if (!senderState) {
        std::cerr << "senderState is invalid. addr: 0x" << std::hex << pkt->getAddr() << std::dec << "\n";
    }
    CPUSidePort* cpuPort = senderState->getCPUPort();
    delete senderState;
    
    if (!cpuPort->sendTimingResp(pkt)) {
        pkt->pushSenderState(new IASUnitSenderState(cpuPort));
        responseQueue.push(pkt);
        DPRINTF(IASUnitDBG, "sendResponse for address %#x, responseQueue: %d [FAIL] pending: %d\n", pkt->getAddr(), responseQueue.size(), pendingAddresses.size());
    } else {
        pendingAddresses.erase(pkt->getAddr());
        // std::cerr << "remove 0x" << std::hex << pkt->getAddr() << std::dec << " in pending. size: " << pendingAddresses.size();
        // std::cerr << "\n";
        DPRINTF(IASUnitHybridMigrationPending, "Removing %#x from pendingAddresses (pending: %d)\n", pkt->getAddr(), pendingAddresses.size());
        stats.pendingRequests = pendingAddresses.size();
        DPRINTF(IASUnitDBG, "sendResponse for address %#x, responseQueue: %d [DONE] pending: %d\n", pkt->getAddr(), responseQueue.size(), pendingAddresses.size());
    }

    // Check if there are some requests to send
    tryScheduleRequest();

    return true;
}

void 
IASUnit::scheduleRequest(PacketPtr pkt)
{
    const Addr paddr = pkt->getAddr();

    MemInterface cur_mem_intr = MemInterface::INTR_0;

    uint64_t migrationLatency = 0;
    bool migration_success = false;
    if (use_hybrid_mem) {
        DPRINTF(IASUnitHybridMemVerbose, "Received request for (original) addr: %#x. %s\n", paddr, pkt->print());
        bool is_migrated_page = isMigratedPage(paddr);

        // Check if we are accessing a migrated page
        if (is_migrated_page) {
            // Update packet address (page is migrated)
            const Addr page_number = paddr >> pageShift;
            const Addr offset = paddr & (pageBytes - 1);
            const Addr new_addr = (functionalMigrationTable[page_number] << pageShift) | offset;
            pkt->setAddr(new_addr);
            cur_mem_intr = MemInterface::INTR_1;

            // Update stats
            if (pkt->isRead()) {
                stats.numReadsMigratedPage++;
                stats.bytesReadMigratedPage += pkt->getSize();
                hybridStatsPeriod.n_dram_bytes_read += pkt->getSize();
            } else {
                stats.numWritesMigratedPage++;
                stats.bytesWriteMigratedPage += pkt->getSize();
                hybridStatsPeriod.n_dram_bytes_write += pkt->getSize();
            }
        } else {
            if (isBlockedByMigrationQueue(paddr)) {
                stats.numFailedAccessesForMigrationToBeScheduled++;
            } else if (isOngoingPageMigration_oldAddress(paddr)) {
                updateAddressIfOngoingMigration(pkt);
                stats.numFailedAccessesForOngoingMigration++;
                cur_mem_intr = MemInterface::INTR_1;
            } else if (checkPageMigration(pkt)) { // Check if page needs to be migrated
                migration_success = doPageMigration(pkt, migrationLatency);

                if (migration_success) {
                    cur_mem_intr = MemInterface::INTR_1;
                    // Check if migration table is full (only FLAT)
                    if (hybridMemoryOrganization == HybridMemoryOrganization::FLAT) {
                        updateMigrationTableStatus(pkt, migrationLatency);
                    }
                    DPRINTF(IASUnitHybridMem, 
                        "Page migration for addr %#x. latency: %d\n", paddr, migrationLatency);
                } else {
                    DPRINTF(IASUnitHybridMem, 
                        "Page migration failed for addr %#x.\n", paddr);
                }
            }
        }
    }

    uint64_t translationLatency = 0;
    uint32_t nMemAcc = 3;

    // Check all the address translation caching structures
    if (use_tlb) {
        bool tlb_l1_hit = false;
        if (pkt->req->isInstFetch()) {
            translationLatency += itlb_lat;
            if (ITLB->lookup(pkt->req->getPaddr(), true)) {
                tlb_l1_hit = true;
                stats.memAccesses_0++;
                stats.itlbHits++;
            } else {
                stats.itlbMisses++;
            }
        } else {
            translationLatency += dtlb_lat;
            if (DTLB->lookup(pkt->req->getPaddr(), true)) {
                tlb_l1_hit = true;
                stats.memAccesses_0++;
                stats.dtlbHits++;
            } else {
                stats.dtlbMisses++;
            }
        } 
        if (!tlb_l1_hit) {
                // Lookup second-level TLB
                bool hit_stlb = false;
                if (use_stlb) {
                    translationLatency += stlb_lat;
                    hit_stlb = STLB->lookup(pkt->req->getPaddr(), true);
                }

                // Enter in this "if", when either STLB is not present or
                // after a STLB miss
                if (!hit_stlb) {
                    if (use_stlb) {
                        stats.stlbMisses++;
                    }

                    // Lookup translation cache
                    if (use_tc) {
                        translationLatency += tc_lat;
                        tc->lookup(pkt->req->getPaddr(), nMemAcc);
                        tc->insert(pkt->req->getPaddr(), 0x0);
                    }

                    // Lookup page walker cache
                    if (use_pwc) {
                        const Addr LEVEL_BITS = 9;
                        const Addr ppn = pkt->req->getPaddr() >> pageShift;
                        for (int curMemAcc = nMemAcc; curMemAcc > 0; curMemAcc--) {
                            translationLatency += pwc_lat;
                            const Addr mask = get_mask(curMemAcc * LEVEL_BITS);
                            Addr ppnToCheck = ppn & mask;
                            if (!pwc->lookup(ppnToCheck, true)) {
                                translationLatency += latencyMemAccess;
                                stats.pwcMisses++;
                                stats.translationTotalMemoryCycles += latencyMemAccess;
                            } else {
                                stats.pwcHits++;
                                stats.translationTotalMemoryCycles += pwc_lat;
                            }
                        } 
                    } else {
                        translationLatency += nMemAcc * latencyMemAccess;
                    }
                } else {
                    if (use_stlb) {
                        stats.stlbHits++;
                    }
                }

                // Update memory state
                updateMemoryState(pkt->getAddr(), cur_mem_intr);

                // Update stats
                stats.dtlbMisses++;
                updateStatsTranslationMemoryAccesses(nMemAcc);
            }
    } else {
        // No TLB: Every translation is 3 accesses to the main memory
        translationLatency = nMemAcc * latencyMemAccess;
        // Update memory state
        updateMemoryState(pkt->getAddr(), cur_mem_intr);
    }

    // Check structures for migration
    if (hybridMemoryOrganization == HybridMemoryOrganization::HIERARCHY) {
        migrationLatency += tag_store_lat + page_counters_lat;
    } else if (hybridMemoryOrganization == HybridMemoryOrganization::FLAT) {
        migrationLatency += migration_table_lat + page_counters_lat;
    }

    // Update statistics
    stats.translationTotalCycles += translationLatency;

    // schedule after "translationLatency + migrationLatency" cycles, starting from the next edge
    auto scheduledTick = clockEdge(Cycles(translationLatency + migrationLatency));

    // Avoid scheduling multiple requests at the same tick
    // uint64_t additional_lat = 1; 
    // while(requestsToSchedule.find(scheduledTick) != requestsToSchedule.end()) {
    //     scheduledTick = clockEdge(Cycles(translationLatency + migrationLatency + additional_lat));
    //     additional_lat++;
    //     std::cerr << "Add 1 cycle on address: 0x" << std::hex << pkt->getAddr() << std::dec << "\n";
    // }
    // Add request to requestsToSchedule
    // requestsToSchedule[scheduledTick] = pkt;
    requestsToSchedule.insert(std::pair(scheduledTick, pkt));
    DPRINTF(IASUnitDBG, "Add pkt to be scheduled. addr %#x, tick: %d\n", pkt->getAddr(), scheduledTick);
    tryScheduleRequest();
}

void
IASUnit::tryScheduleRequest()
{
    const Tick cur_tick = curTick();

    PacketPtr pkt_to_reschedule = nullptr;

    // Add all expired requests to requestQueue
    std::vector<std::multimap<Tick,PacketPtr>::iterator> packets_to_erase;
    for (auto iter = requestsToSchedule.begin(); iter != requestsToSchedule.end(); iter++) {
        if (iter->first <= cur_tick) {
            auto pkt = iter->second;
            if (addrIsInMigrationQueue(pkt->getAddr())) {
                if (!pkt_to_reschedule && !checkPendingRequestsOnPage(pkt->getAddr())) {
                    packets_to_erase.push_back(iter);
                    pkt_to_reschedule = pkt;
                }
            } else if (isBlockedByMigration(pkt->getAddr())) {
                DPRINTF(IASUnitDBG, "Cannot schedule %#x, ongoing migration\n", pkt->getAddr());
                printOnGoingMigrations();
            } else {
                requestQueue.push(pkt);
                packets_to_erase.push_back(iter);
                DPRINTF(IASUnitDBG, "Adding %#x to requestQueue because %d <= %d\n",
                        pkt->getAddr(), iter->first, cur_tick);
            }
        }
    }
    // Clean requestsToSchedule
    for (auto iter : packets_to_erase) {
        requestsToSchedule.erase(iter);
    }

    // Schedule packet again
    if (pkt_to_reschedule) {
        DPRINTF(IASUnitHybridMigrationSchedule, "No more pendings [1], reschedule: %#x\n", pkt_to_reschedule->getAddr());
        printMigrationQueue();
        scheduleRequest(pkt_to_reschedule);
    }

    if (forwardRequestEvent.scheduled()) {
        return;
    }

    std::multimap<Tick,PacketPtr>::iterator packet_to_erase;
    if (requestsToSchedule.size()) {
        auto nextToSchedule = requestsToSchedule.end();
        for (auto iter = requestsToSchedule.begin(); iter != requestsToSchedule.end(); iter++) {
            PacketPtr pkt = iter->second;
            if (addrIsInMigrationQueue(pkt->getAddr())) {
                if (!pkt_to_reschedule && !checkPendingRequestsOnPage(pkt->getAddr())) {
                    pkt_to_reschedule = pkt;
                    packet_to_erase = iter;
                }
                continue;
            } else if (isBlockedByMigration(pkt->getAddr())) {
                // Skip packets that are currently migrating
                printOnGoingMigrations();
                continue;
            } else {
                // Found the next packet to schedule
                nextToSchedule = iter;
                break;
            }
        }

        // Reschedule packet for a migration
        if (pkt_to_reschedule) {
            DPRINTF(IASUnitHybridMigrationSchedule, "No more pendings [2], reschedule: %#x\n", pkt_to_reschedule->getAddr());
            requestsToSchedule.erase(packet_to_erase);
            scheduleRequest(pkt_to_reschedule);
        }

        // Schedule packet (if found) 
        if (nextToSchedule != requestsToSchedule.end() && !forwardRequestEvent.scheduled()) {
            requestQueue.push(nextToSchedule->second);
            DPRINTF(IASUnitPorts, "Schedule request at tick %d for addr #%x\n",
                    nextToSchedule->first, (nextToSchedule->second)->getAddr());
            const Tick scheduled_tick = std::max(nextToSchedule->first, nextCycle());
            schedule(forwardRequestEvent, scheduled_tick);
            requestsToSchedule.erase(nextToSchedule);

            // Update stats
            stats.memTotTicks += nextToSchedule->first - curTick();

            return;
        }
    }

    if (requestQueue.size() && !forwardRequestEvent.scheduled()) {
        schedule(forwardRequestEvent, nextCycle());
    }
}

void
IASUnit::forwardRequest()
{
    if (requestQueue.size()) {
        PacketPtr pkt = requestQueue.front();
        requestQueue.pop();
        tryFinishMigration(pkt);
        sendRequest(pkt, true);
    }

    tryScheduleRequest();
}

void
IASUnit::scheduleResponse(PacketPtr pkt)
{
    tryFinishMigration(pkt);

    // Handle migrated packets
    if (use_hybrid_mem) {
        const Addr current_page_number = pkt->getAddr() >> pageShift;
        if (invertedMigrationTable.find(current_page_number) != invertedMigrationTable.end()) {
            const Addr previous_page_number = invertedMigrationTable[current_page_number];
            const Addr offset = pkt->getAddr() & (pageBytes - 1);
            const Addr previous_address = (previous_page_number << pageShift) | offset;
            DPRINTF(IASUnitDBG, "Reset address for resp packet. current: %#x, restore: %#x\n",
                    pkt->getAddr(), previous_address);
            pkt->setAddr(previous_address);
        }
    }

    responseQueue.push(pkt);

    if (forwardResponseEvent.scheduled()) {
        tryScheduleRequest();
        return;
    }

    auto scheduledTick = nextCycle();
    schedule(forwardResponseEvent, scheduledTick);

    // Update statistics
    stats.memTotTicks += scheduledTick - curTick();

    tryScheduleRequest();

}


void
IASUnit::forwardResponse()
{
    if (!responseQueue.empty()) {
        PacketPtr pkt = responseQueue.front();
        responseQueue.pop();
        sendResponse(pkt);
        // std::cerr << "response queue: " << responseQueue.size() << "\n";
    }

    if (!responseQueue.empty() && (!forwardResponseEvent.scheduled())) {
        schedule(forwardResponseEvent, nextCycle());
    }
}

Port& 
IASUnit::getPort(const std::string& port_name, PortID idx) 
{
    if (port_name == "cpu_side_ports") {
        if (idx >= static_cast<PortID>(cpuPorts.size()))
            panic("IASUnit::getPort: unknown cpu-side port idx %d\n", idx);
        return *cpuPorts[idx];
    } else if (port_name == "mem_side_ports") {
        if (idx >= static_cast<PortID>(memPorts.size()))
            panic("IASUnit::getPort: unknown mem-side port idx %d\n", idx);
        return *memPorts[idx];
    } else
        panic("IASUnit::getPort: unknown port: %s\n", port_name);
}

void
IASUnit::updateMemoryState(const Addr ias_addr, const MemInterface intr)
{
    const Addr ias_page = ias_addr >> pageShift;
    DPRINTF(IASUnitMem,"Update for page %x \n", ias_page);
    
    bool pageFault = false;
    bool isOOM = false;
    float memUsage = 0.0;
    if (intr == MemInterface::INTR_0) {
        memoryStateIntr_0->updateState(ias_addr, pageFault, isOOM, memUsage);
    } else if (intr == MemInterface::INTR_1) {
        memoryStateIntr_1->updateState(ias_addr, pageFault, isOOM, memUsage);
    } else {
        panic("Invalid memory interface for memory state update");
    }

    if (pageFault && (intr == MemInterface::INTR_0)) {
        DPRINTF(IASUnitMem,"Page %x not mapped: raise LxPageFault\n", 
            ias_page);
        stats.numPageFaults++;
    }
}

void
IASUnit::updateStatsTranslationMemoryAccesses(const uint64_t nMemAcc)
{
    if (nMemAcc == 1) {
        stats.memAccesses_1++;
        stats.translationMemTotalAccesses += 1;
    } else if (nMemAcc == 2) {
        stats.memAccesses_2++;
        stats.translationMemTotalAccesses += 2;
    } else if (nMemAcc == 3) {
        stats.memAccesses_3++;
        stats.translationMemTotalAccesses += 3;
    } else {
        fatal("Invalid nMemAcc");
    }
}

void 
IASUnit::sendRangeChange(PortID index)
{ 
    cpuPorts[index]->sendRangeChange();
}

AddrRangeList 
IASUnit::getAddrRanges(PortID index)
{ 
    return memPorts[index]->getAddrRanges(); 
}

void 
IASUnit::updateStatsRecvRequest(PacketPtr pkt) 
{
    if (pkt->isRead()) {
        if (pkt->req->isInstFetch())
            stats.memReads_inst++;
        else
            stats.memReads_data++;
        stats.memReads_total++;
    } else {
        stats.memWrites_data++;
    }
    stats.memTotalAccesses++;
}

PacketPtr
IASUnit::createPacket(Addr addr, int size, Request::Flags flags, 
                            RequestorID id, bool is_read)
{
    RequestPtr req = std::make_shared<Request>(
        addr, size, flags, id);
    
    PacketPtr pkt = new Packet(req, is_read ? MemCmd::ReadReq : MemCmd::WriteReq);

    if (is_read) {
        pkt->allocate();
    }

    return pkt;
}

void
IASUnit::updatePhysicalPageCounter(const Addr addr, const bool is_read, const bool *is_row_hit)
{   
    if (!use_hybrid_mem) {
        return;
    }

    // Check memory address range (count only NVM (mem0) accesses)
    if (!memIntr_0->getAddrRange().contains(addr)) {
        return;
    }

    // Count only pages accessed during detailed execution
    if (cpu->baseStats.numInsts.value() < MIN_CPU_INSTRUCTIONS) {
        return;
    }

    const Addr page_num = addr >> pageShift;
    
    if (hybridMigrationPolicy == HybridMigrationPolicy::RBL) {
        assert(is_row_hit != nullptr);
        // const int64_t delta = is_read ? 1 : std::max(1, int(memIntr_0->tWR/memIntr_1->tWR*0.5));
        const int64_t delta = is_read ? 1 : 2;
        if (!(*is_row_hit)) {
            // Row miss
            physicalPageCounter[page_num] += delta;
            stats.rowMisses++;
        } else {
            stats.rowHits++;
        }
    } else {
        const int64_t delta = is_read ? 1 : 4;
        physicalPageCounter[page_num] += delta;

        if (*is_row_hit) {
            stats.rowHits++;
        } else {    
            stats.rowMisses++;
        }
    }

    // Avoid negative values
    physicalPageCounter[page_num] = std::max((int64_t)0, physicalPageCounter[page_num]);
}

void
IASUnit::removePendingAddress(const PacketPtr pkt)
{
    DPRINTF(IASUnitDBG, "[removePendingAddress] for addr %#x\n", pkt->getAddr());

    // Restore address if needed
    if (use_hybrid_mem) {
        const Addr current_page_number = pkt->getAddr() >> pageShift;
        if (invertedMigrationTable.find(current_page_number) != invertedMigrationTable.end()) {
            const Addr previous_page_number = invertedMigrationTable[current_page_number];
            const Addr offset = pkt->getAddr() & (pageBytes - 1);
            const Addr previous_address = (previous_page_number << pageShift) | offset;
            DPRINTF(IASUnitDBG, "Reset address for resp packet no-response. current: %#x, restore: %#x\n",
                    pkt->getAddr(), previous_address);
            pkt->setAddr(previous_address);
        }
    }

    pendingAddresses.erase(pkt->getAddr());
    // std::cerr << "remove 0x" << std::hex << pkt->getAddr() << std::dec << " in pending. size: " << pendingAddresses.size();
    // std::cerr << "\t[NO need response]\n";
    DPRINTF(IASUnitHybridMigrationPending, "Removing %#x from pendingAddresses no-response (pending: %d)\n", pkt->getAddr(), pendingAddresses.size());
    stats.pendingRequests = pendingAddresses.size();
    stats.numNonResponses++;
}

void
IASUnit::checkMigrationReset()
{
    if (curCycle() > nextMigrationReset) {
        // Reset counters
        resetPhysicalPageCounter();
        nextMigrationReset += migrationResetPeriod;
        // Update migration threshold
        updateMigrationThreshold();
        // Clean stats counters
        cleanHybridStatsPeriod();
        // Clean migration queue
        if (migrationQueue.size()) {
            std::cerr << "[MIGRATION]: Resetting migration queue. size: " << migrationQueue.size() << "\n";
            migrationQueue.clear();
        }
    }
}

void
IASUnit::resetPhysicalPageCounter()
{
    physicalPageCounter.clear();
}


void
IASUnit::cleanHybridStatsPeriod()
{
    hybridStatsPeriod.n_migrations = 0;
    hybridStatsPeriod.n_dram_bytes_read = 0;
    hybridStatsPeriod.n_dram_bytes_write = 0;
}

void
IASUnit::updateMigrationThreshold()
{
    if (!useAdaptiveMigrationThreshold) {
        return;
    }

    // Get time values
    const float t_read_nvm = memIntr_0->tRCD_RD;
    const float t_read_dram = memIntr_1->tRCD_RD;
    const float t_write_nvm = memIntr_0->tWR;
    const float t_write_dram = memIntr_1->tWR;
    const float t_migration = (memIntr_0->tRCD_RD + memIntr_1->tWR);
    const float TRANSFER_SIZE = 32;

    // Get net benefit
    const int64_t migration_ticks = getMigrationLatencyTicks();
    const int64_t cost = std::max((int64_t)1, int64_t(hybridStatsPeriod.n_migrations) * migration_ticks);
    const int64_t benefit = std::max((int64_t)1, int64_t(
        (hybridStatsPeriod.n_dram_bytes_read / TRANSFER_SIZE)  * (t_read_nvm - t_read_dram ) +\
        (hybridStatsPeriod.n_dram_bytes_write / TRANSFER_SIZE) * (t_write_nvm - t_write_dram)
    ));
    const int64_t net_benfit = benefit - cost;

    // std::cout << "cost: " << cost << ", benefit: " << benefit << " | net: " << net_benfit << "\n";
    // std::cout << t_read_nvm << ", " << t_read_dram << ", " << t_write_nvm << ", " << t_write_dram << ", " << t_migration << "\n";
    // std::cout << "hybrid stats: n_mig: " << hybridStatsPeriod.n_migrations << ", dram_bytes_read: " << hybridStatsPeriod.n_dram_bytes_read << ", dram_bytes_write: " << hybridStatsPeriod.n_dram_bytes_write << "\n";
    // std::cout << "migration_threshol: " << migrationThreshold << "\n";

    // Hill climbing
    const int64_t delta = pageBytes / 4096;
    const uint64_t prev_migration_threshold = migrationThreshold;
    if (net_benfit < 0) {
        migrationThreshold += delta;
    } else if (net_benfit > hybridStatsPeriod.last_net_benefit) {
        if (hybridStatsPeriod.last_was_increment) {
            migrationThreshold += delta;
        } else {
            migrationThreshold -= delta;
        }
    } else {
        if (hybridStatsPeriod.last_was_increment) {
            migrationThreshold -= delta;
        } else {
            migrationThreshold += delta;
        }
    }

    migrationThreshold = std::max((int64_t)0, migrationThreshold);

    DPRINTF(IASUnitHybridMigrationThreshold, "cost: %lu | benefit: %lu\n", cost, benefit);
    DPRINTF(IASUnitHybridMigrationThreshold, "cost: %lu * %lu * %lu\n", hybridStatsPeriod.n_migrations, pageBytes, t_migration);
    DPRINTF(IASUnitHybridMigrationThreshold, "net benefit: %lu (old: %lu), migration threshold: %d, n-migrations: %d\n\n",
                net_benfit, hybridStatsPeriod.last_net_benefit, migrationThreshold, stats.numMigrations.value());

    // Update hybrid stats for the period
    hybridStatsPeriod.last_net_benefit = net_benfit;
    hybridStatsPeriod.last_was_increment = (migrationThreshold > prev_migration_threshold) ? true : false;

    // Update stats
    stats.totMigrationThresholds += migrationThreshold;
    stats.numResetPeriods++;
    stats.migrationThresholdPerPeriod.sample(migrationThreshold);
}


bool
IASUnit::isMigratedPage(const Addr addr)
{
    const Addr page_number = addr >> pageShift;

    bool tag_store_miss = false;
    if (hybridMemoryOrganization == HybridMemoryOrganization::HIERARCHY) {
        if (!tagStore->lookup(page_number, false)) {
            stats.tagStoreMisses++;
            tag_store_miss = true;
            // return false;
        } else {
            stats.tagStoreHits++;
            tag_store_miss = false;
        }
        DPRINTF(IASUnitHierarchy, "Check is migrated %#x (addr: %#x). tagStore miss: %d\n", page_number, addr, tag_store_miss);

        if (tag_store_miss) {
            return false;
        }
    }

    if (functionalMigrationTable.find(page_number) != functionalMigrationTable.end()) {
        return true;
    }
    return false;
}

void
IASUnit::updateAddressIfOngoingMigration(PacketPtr pkt)
{
    const Addr old_addr = pkt->getAddr();
    const Addr old_page_num = old_addr >> pageShift;
    const Addr offset = old_addr & (pageBytes - 1);

    Addr new_page_num = tmpMigrationTable[old_page_num];
    Addr new_addr = (new_page_num << pageShift) | offset;

    pkt->setAddr(new_addr);

    DPRINTF(IASUnitDBG, "Updating address for a migration. from %#x to %#x\n", old_addr, new_addr);
}

void
IASUnit::updateAddressBlockedPackets(const Addr old_addr, const Addr new_addr)
{
    const Addr old_page_num = old_addr >> pageShift;
    assert(migrationQueue.find(old_page_num) != migrationQueue.end());

    for (auto request_to_schedule : requestsToSchedule) {
        PacketPtr pkt = request_to_schedule.second;
        const Addr pkt_addr = pkt->getAddr();
        const Addr pkt_page_num = pkt_addr >> pageShift;
        if (pkt_page_num == old_page_num) {
            const Addr new_page_num = new_addr >> pageShift;
            const Addr offset = pkt_addr & (pageBytes - 1);
            const Addr pkt_new_addr = (new_page_num << pageShift) | offset;
            pkt->setAddr(pkt_new_addr);
            DPRINTF(IASUnitHybridMigrationSchedule, "Updating blocked packet address after migration. old: %#x, new: %#x\n",
                pkt_addr, pkt_new_addr);
        }
    }
}

bool
IASUnit::isBlockedByMigrationQueue(const Addr addr) {
    const Addr page_num = addr >> pageShift;

    auto iter = migrationQueue.find(page_num);
    
    if (iter == migrationQueue.end()) {
        return false;
    }

    if (iter->second == addr) {
        return false;
    }

    if (iter->first == page_num) {
        return true;
    }

    return false;

    // return migrationQueue.find(page_num) != migrationQueue.end();
}

bool
IASUnit::isOngoingPageMigration_oldAddress(const Addr addr)
{
    // In this case, addr is supposed to be an address of the "old" memory
    // The method checks if the page we are trying to access is on migration
    // It is used by scheduleRequest method to update the address of a packer

    if (!use_hybrid_mem) {
        return false;
    }
        
    const Addr page_number = addr >> pageShift;
    return tmpMigrationTable.find(page_number) != tmpMigrationTable.end();
}

bool
IASUnit::isOngoingPageMigration(const Addr addr)
{
    // In this case, addr is supposed to be an address of the "new" memory
    // The method checks if the page we are trying to access is on migration

    if (!use_hybrid_mem) {
        return false;
    }

    const Addr page_number = addr >> pageShift;
    return tmpInvertedMigrationTable.find(page_number) != tmpInvertedMigrationTable.end();
}

bool
IASUnit::isOngoingAddrMigration(const Addr addr)
{
    // In this case, addr is supposed to be an address of the "new" memory
    // The method checks if we are dealing with the address that caused the migration

    if (!use_hybrid_mem) {
        return false;
    }

    return ongoingMigrationsAddr.find(addr) != ongoingMigrationsAddr.end();
}

bool
IASUnit::isBlockedByMigration(const Addr addr)
{
    if (!use_hybrid_mem) {
        return false;
    }
    
    if (isOngoingAddrMigration(addr)) {
        return false;
    }

    if (isOngoingPageMigration(addr)) {
        return true;
    }

    return false;
}

void
IASUnit::tryFinishMigration(const PacketPtr pkt)
{
    if (use_hybrid_mem) {
        const Addr addr = pkt->getAddr();
        const Addr page_num = addr >> pageShift;
        if (ongoingMigrationsAddr.find(addr) != ongoingMigrationsAddr.end()) {
            const Addr old_page_num = tmpInvertedMigrationTable[page_num];

            // Check tag store
            if (hybridMemoryOrganization == HybridMemoryOrganization::HIERARCHY) {
                bool isEviction = false;
                uint64_t original_page = 0x0;
                tagStore->insert(old_page_num, old_page_num, &isEviction, &original_page);
                DPRINTF(IASUnitHierarchy, "Insert page in tag-store. page: %#x, is-eviction: %#x, removed page: %#x\n",
                    old_page_num, isEviction, original_page);
                if (isEviction) {
                    // Remove page from tag store
                    Addr victim_page_num = functionalMigrationTable[original_page];
                    assert(functionalMigrationTable.find(original_page) != functionalMigrationTable.end());
                    assert(invertedMigrationTable.find(victim_page_num) != invertedMigrationTable.end());
                    // Remove page from DRAM
                    uint64_t eviction_lat = 0;
                    if (!doPageEviction(pkt, eviction_lat, &victim_page_num)) {
                        return;
                    }
                    // Update stats
                    stats.tagStoreEvictions++;
                }
            }

            // Update internal migration tables
            functionalMigrationTable[old_page_num] = page_num;
            currentMigrationTableSize++;
            updateMigrationTableLRU(old_page_num);
            invertedMigrationTable[page_num] = old_page_num;
            // Remove ongoing migration
            ongoingMigrationsAddr.erase(addr);
            // Remove tmp data
            tmpInvertedMigrationTable.erase(page_num);
            tmpMigrationTable.erase(old_page_num);

            DPRINTF(IASUnitDBG, "Removing ongoing migration for addr %#x\n", addr);
            printMigrationTable();

            // Update stats
            stats.numMigrations++;
            stats.migratedBytes += pageBytes;

            // Update hybrid stats of the period
            hybridStatsPeriod.n_migrations++;
        }
    }
}

void
IASUnit::updateMigrationTableLRU(const Addr page_num)
{
    auto page_iter = std::find(migrationTableLRU.begin(), migrationTableLRU.end(), page_num);
    if (page_iter != migrationTableLRU.end()) {
        migrationTableLRU.erase(page_iter);
    }
    migrationTableLRU.push_front(page_num);
}   

void
IASUnit::updateMigrationTableStatus(PacketPtr pkt, uint64_t& migration_latency)
{
    // It should be called only in FLAT mode
    if (currentMigrationTableSize > (migrationTableSize-2)) {
        // Do OS reverse mapping
        DPRINTF(IASUnitHybridMemFLAT, "OS reverse mapping for %x\n", pkt->getAddr());
        migration_latency += os_rmap_lat;
        stats.numOSRmap++;
        currentMigrationTableSize--;

        // Flush related cache lines
        const Addr victim_page_number = getVictimPageMigrationTable();
        flushCaches(victim_page_number);
    }
}

bool 
IASUnit::checkPageMigration(const PacketPtr pkt)
{
    // Skip migration if connected cpu did not commit instructions yet
    if (cpu->baseStats.numInsts.value() < MIN_CPU_INSTRUCTIONS) {
        return false;
    }

    // Skip migration if maximum number of ongoing migrations is reached
    if (MAX_ONGOING_MIGRATIONS > 0 && ongoingMigrationsAddr.size() >= MAX_ONGOING_MIGRATIONS) {
        stats.numMigrationBlockedByOnGoing++;
        return false;
    }

    // Skip if it is a instruction page (debug)
    if (pkt->req->isInstFetch()) {
        return false;
    }

    // Skip migration if the max migration number is reached
    if (MAX_N_MIGRATIONS > 0 && functionalMigrationTable.size() >= MAX_N_MIGRATIONS) {
        return false;
    }

    const Addr addr = pkt->getAddr();
    const bool is_write = !pkt->isRead();

    // Check migration, based on the selected policy
    if (hybridMigrationPolicy == HybridMigrationPolicy::ALL) {
        return checkPageMigrationALL(addr);
    }
    if (hybridMigrationPolicy == HybridMigrationPolicy::THRESHOLD) {
        return checkPageMigrationTHRESHOLD(addr, is_write);
    }
    if (hybridMigrationPolicy == HybridMigrationPolicy::RBL) {
        return checkPageMigrationRBL(addr);
    }
    return false;
}

bool
IASUnit::checkPageMigrationALL(const Addr addr)
{
    panic("IASUnit::checkPageMigeationALL unimplemented");
}

bool
IASUnit::checkPageMigrationTHRESHOLD(const Addr addr, const bool is_write)
{
    const Addr page_number = addr >> pageShift;
    if (physicalPageCounter[page_number] <= migrationThreshold) {
        DPRINTF(IASUnitHybridMemVerbose, "Cannot move %#x (%#x), n. accesses: %d\n", addr, page_number, physicalPageCounter[page_number]);
        return false;
    }

    // Insert the page in migrationQueue
    if (migrationQueue.find(page_number) == migrationQueue.end()) {
        migrationQueue[page_number] = addr;
        DPRINTF(IASUnitHybridMigrationSchedule, "Inserting %#x in migrationQueue (address: %#x)\n", page_number, addr);
    }

    // Avoid page migration for pages of "pending packets"
    if (checkPendingRequestsOnPage(addr)) {
        printMigrationQueue();
        stats.numFailedMigrationForPendingRequests++;
        return false;
    }
    
    if (is_write) {
        DPRINTF(IASUnitDBG, "Migrating page after write: %#x\n", addr);
    }
    return true;
}

bool
IASUnit::checkPageMigrationRBL(const Addr addr)
{
    const Addr page_number = addr >> pageShift;
    if (physicalPageCounter[page_number] <= migrationThreshold) {
        DPRINTF(IASUnitHybridMemVerbose, "Cannot move %#x (%#x), n. accesses: %d\n", addr, page_number, physicalPageCounter[page_number]);
        return false;
    }

    // Insert the page in migrationQueue
    if (migrationQueue.find(page_number) == migrationQueue.end()) {
        migrationQueue[page_number] = addr;
        DPRINTF(IASUnitHybridMigrationSchedule, "Inserting %#x in migrationQueue (address: %#x)\n", page_number, addr);
    }

    // Avoid page migration for pages of "pending packets"
    if (checkPendingRequestsOnPage(addr)) {
        printMigrationQueue();
        stats.numFailedMigrationForPendingRequests++;
        return false;
    }

    return true;
}

bool
IASUnit::checkPendingRequestsOnPage(const Addr addr)
{
    const Addr page_number = addr >> pageShift;
    for (auto pending_addr : pendingAddresses) {
        const Addr pending_page_num = pending_addr >> pageShift;
        if (page_number == pending_page_num) {
            return true;
        }
    }
    return false;
}

bool
IASUnit::addrIsInMigrationQueue(const Addr addr) {
    const Addr page_num = addr >> pageShift;

    auto iter = migrationQueue.find(page_num);

    if (iter == migrationQueue.end()) {
        return false;
    }

    return iter->second == addr;
}

bool
IASUnit::doPageMigration(PacketPtr pkt, uint64_t& migration_latency)
{
    uint64_t latency = 0;

    // Check if migration source page is correct
    // assert(memIntr_0->getAddrRange().contains(pkt->getAddr()));
        
    // Check if destination memory is full
    if (memoryStateIntr_1->getNumberFreePages() < 5) {
        DPRINTF(IASUnitHybridMem, "Mem 1 is full. Doing eviction\n");
        DPRINTF(IASUnitHierarchy, "Mem 1 is full. Doing eviction\n");
        uint64_t eviction_latency = 0;
        if (!doPageEviction(pkt, eviction_latency)) {
            return false;
        }
        latency += eviction_latency;
        stats.numDRAMEvictions++;
    }
    
    // Page migration
    const Addr old_page_number = pkt->getAddr() >> pageShift;
    const Addr new_page_number = getSecondaryPageFromPrimaryPage(old_page_number);
    const Addr old_addr = pkt->getAddr();
    const Addr new_addr = (new_page_number << pageShift) | (pkt->getAddr() & (pageBytes - 1));
    tmpInvertedMigrationTable[new_page_number] = old_page_number;
    tmpMigrationTable[old_page_number] = new_page_number;
    for(auto offset = 0; offset < pageBytes; offset += PKT_SIZE) {
        // Compute addresses
        const Addr old_addr = (old_page_number << pageShift) | offset;
        const Addr new_addr = (new_page_number << pageShift) | offset;

        // Send functional read request to original memory
        Request::Flags flags = 0x0;
        PacketPtr read_pkt = createPacket(old_addr, PKT_SIZE, flags,
                                            pkt->requestorId(), true);

        memIntr_0->functionalAccess(read_pkt);
        latency += memIntr_0->tRCD_RD;

        // Send functional write request to new memory
        PacketPtr write_pkt = createPacket(new_addr, PKT_SIZE, flags,
                                            pkt->requestorId(), false);
        write_pkt->dataDynamic(read_pkt->data);

        memIntr_1->functionalAccess(write_pkt);
        memoryStateIntr_1->insert(write_pkt->getAddr());
        latency += memIntr_1->tWR;
    

        DPRINTF(IASUnitHybridMemVerbose, "Migrating addr %#x to %#x\n",
                                            old_addr, new_addr);
    }

    // Set new address
    pkt->setAddr(new_addr);

    // Update addresses of packets that were waiting for the migration
    updateAddressBlockedPackets(old_addr, new_addr);

    // Remove page from migration queue
    migrationQueue.erase(old_page_number);
    DPRINTF(IASUnitHybridMigrationSchedule, "Removing %#x from migrationQueue\n", old_page_number);

    // Update ongoing migrations table
    ongoingMigrationsAddr.insert(pkt->getAddr());
    DPRINTF(IASUnitDBG, "Inserting in ongoing migrations %#x. Old address: %#x\n", pkt->getAddr(), old_addr);

    // Set migration latency in terms of cycles in the IAS Unit clock domain
    if (freeMigration) {
        migration_latency = 0;
    } else {
        // migration_latency = getObjectCyclesFromGlobalCycles(latency);
        migration_latency = getMigrationLatencyCycles();
    }

    // std::cerr << "[TIME-REAL]: Doing page migration in " << migration_latency << " cycles\n";

    // Update stats
    stats.totMigrationCycles += migration_latency;

    printMigrationTable();

    return true;
}

bool
IASUnit::doPageEviction(PacketPtr pkt, uint64_t& eviction_latency, Addr* victim_page_num)
{
    // Select page from DRAM (if not provided)
    if (!victim_page_num) {
        victim_page_num = new Addr;
        *victim_page_num = memoryStateIntr_1->getLRUPage();
        // std::cerr << "get LRU page from memory: 0x" << std::hex << (*victim_page_num) << std::dec << "\n"; 
    }
    // std::cerr << "I had the victim page: 0x" << std::hex << (*victim_page_num) << std::dec << "\n"; 

    // Check pending addresses on victim page
    if (invertedMigrationTable.find((*victim_page_num)) != invertedMigrationTable.end()) {
        if (checkPendingRequestsOnPage(invertedMigrationTable[(*victim_page_num)])) {
            stats.numFailedEvictionForPendingRequests++;
            return false;
        }
    }

    printMigrationQueue();

    // Use inverted migration table to select page in NVM
    const Addr new_page_number = invertedMigrationTable[(*victim_page_num)];
    DPRINTF(IASUnitHierarchy, "Removing %#x from page table (eviction), prev: %#x\n", (*victim_page_num), new_page_number);


    // Restore NVM page
    for(auto offset = 0; offset < pageBytes; offset += PKT_SIZE) {
        // Compute addresses
        const Addr old_addr = ((*victim_page_num) << pageShift) | offset;
        const Addr new_addr = (new_page_number << pageShift) | offset;

        // Send functional read request to original memory
        Request::Flags flags = 0x0;
        PacketPtr read_pkt = createPacket(old_addr, PKT_SIZE, flags,
                                            pkt->requestorId(), true);

        memIntr_1->functionalAccess(read_pkt);
        eviction_latency += memIntr_1->tRCD_RD;

        // Send functional write request to new memory
        PacketPtr write_pkt = createPacket(new_addr, PKT_SIZE, flags,
                                            pkt->requestorId(), false);
        write_pkt->dataDynamic(read_pkt->data);

        memIntr_0->functionalAccess(write_pkt);
        memoryStateIntr_0->insert(write_pkt->getAddr());
        eviction_latency += memIntr_0->tWR;
    }
    // Remove page from DRAM
    memoryStateIntr_1->remove((*victim_page_num)<<pageShift);
    // Clean inverted migration table
    invertedMigrationTable.erase((*victim_page_num));
    // Clean migration table
    functionalMigrationTable.erase(new_page_number);
    // Clean tag store
    if (hybridMemoryOrganization == HybridMemoryOrganization::HIERARCHY) {
        // Clean tag store
        tagStore->remove(new_page_number);
    }
    return true;
}

Addr
IASUnit::getSecondaryPageFromPrimaryPage(const Addr primary_page) 
{
    // Get free page number from memory
    return memoryStateIntr_1->getFreePageNumber();
}

Addr
IASUnit::getPrimaryPageFromSecondaryPage(const Addr secondary_page)
{
    if (!use_hybrid_mem) {
        return 0x0;
    }

    const Addr secondary_page_addr = secondary_page << pageShift;
    if (memIntr_1->getAddrRange().contains(secondary_page_addr)) {
        // Get page number from inverted page table
        // assert(invertedMigrationTable.find(secondary_page) != invertedMigrationTable.end());
        return invertedMigrationTable[secondary_page];
    }
    return 0x0;
    // return ((secondary_page << pageShift) & (secondMemoryAddress-1)) >> pageShift;
}

void
IASUnit::printPhysicalPageCounter()
{
    DPRINTF(IASUnitHybridMemVerbose, "------------------------------------\n");
    DPRINTF(IASUnitHybridMemVerbose, "Physical page accesses\n");
    for (auto info : physicalPageCounter) {
        DPRINTF(IASUnitHybridMemVerbose, "\t%#x\t%d\n", info.first, info.second);
    }

    DPRINTF(IASUnitHybridMemVerbose, "------------------------------------\n");
}

void
IASUnit::printOnGoingMigrations()
{
    DPRINTF(IASUnitDBG, "-------------------------------------------------\n");
    DPRINTF(IASUnitDBG, "OnGoing migrations:\n");
    for (auto addr : ongoingMigrationsAddr) {
        DPRINTF(IASUnitDBG, "\t%#x [%#x]\n", addr, (addr >> pageShift));
    }
    DPRINTF(IASUnitDBG, "-------------------------------------------------\n");
}

void
IASUnit::printMigrationQueue()
{
    DPRINTF(IASUnitHybridMigrationSchedule, "-------------------------------------------------\n");
    DPRINTF(IASUnitHybridMigrationSchedule, "Migration Queue:\n");
    for (auto iter : migrationQueue) {
        DPRINTF(IASUnitHybridMigrationSchedule, "\t%#x (%#x)\n", iter.first, iter.second);
    }
    DPRINTF(IASUnitHybridMigrationSchedule, "Pending requests\n");
    for (auto pending_addr: pendingAddresses) {
        DPRINTF(IASUnitHybridMigrationSchedule, "\t%#x\n", pending_addr);
    }
    DPRINTF(IASUnitHybridMigrationSchedule, "-------------------------------------------------\n");
}

void
IASUnit::printMigrationTable()
{
    DPRINTF(IASUnitHierarchy, "-------------------------------------------\n");
    DPRINTF(IASUnitHierarchy, "Migration Table (pages)\n");
    DPRINTF(IASUnitHierarchy, "Mem1\tMem2\n");
    for (auto info : functionalMigrationTable) {
        DPRINTF(IASUnitHierarchy, "%#x\t%#x\n", info.first, info.second);
    }
    DPRINTF(IASUnitHierarchy, "-------------------------------------------\n");

    DPRINTF(IASUnitHybridMem, "-------------------------------------------\n");
    DPRINTF(IASUnitDBG, "-------------------------------------------\n");
    DPRINTF(IASUnitDBG, "Migration Table (pages)\n");
    DPRINTF(IASUnitDBG, "Mem1\tMem2\n");
    for (auto info : functionalMigrationTable) {
        DPRINTF(IASUnitDBG, "%#x\t%#x\n", info.first, info.second);
    }
    DPRINTF(IASUnitDBG, "-------------------------------------------\n");
    // DPRINTF(IASUnitDBG, "Inverted Migration Table (pages)\n");
    // DPRINTF(IASUnitDBG, "Mem2\tMem1\n");
    // for (auto info : invertedMigrationTable) {
    //     DPRINTF(IASUnitDBG, "%#x\t%#x\n", info.first, info.second);
    // }
    // DPRINTF(IASUnitDBG, "-------------------------------------------\n");
}

/**
* Methods used to obtain IAS Unit cycles given the cycles references to 
* global tick (generally 1THz).
*/
uint64_t 
IASUnit::getObjectCyclesFromGlobalCycles(const uint64_t cycles_global)
{
    /* Since: 
    *   time = cycles_global / freq_global
    *   time = cycles_object / freq_object
    *   clockPeriod() = freq_global / freq_object
    * 
    *  So: 
    *   cycles_object = time / freq_object = (cycles_global / freq_global) / freq_object
        --> cycles_object = cycles_global / clockPeriod()
    */
    return uint64_t(cycles_global / clockPeriod());
}

void
IASUnit::setCPU(BaseCPU* _cpu)
{ 
    cpu = _cpu; 
    std::cerr << "[INFO] Connect IASUnit to " << cpu->name() << "\n";
}

bool
IASUnit::lookupMigrationTable(const Addr page_number, Addr& new_page_number) {
    if (functionalMigrationTable.find(page_number) != functionalMigrationTable.end()) {
        new_page_number = functionalMigrationTable[page_number];
        return true;
    } else {
        return false;
    }
}

bool
IASUnit::lookupMigrationTable(const Addr page_number) {
    return functionalMigrationTable.find(page_number) != functionalMigrationTable.end();
}

Addr
IASUnit::getVictimPageMigrationTable()
{
    if (!migrationTableLRU.size()) {
        std::cerr << "Hey Hey, migrationTableLRU is empty\n";
    }

    auto page_number = migrationTableLRU.back();
    migrationTableLRU.pop_back();
    return page_number;
}

void
IASUnit::flushCaches(const Addr victim_page_number)
{
    Addr victim_page_addr = victim_page_number << pageShift;
    for (auto addr = victim_page_addr; addr < (victim_page_addr+pageBytes); addr += CACHE_BLK_SIZE) {
        cacheL3->invalidateBlock(addr);
        cacheL2->invalidateBlock(addr);
        cacheL1I->invalidateBlock(addr);
        cacheL1D->invalidateBlock(addr);
    }
}

void
IASUnit::dummyMigration(const Addr page_num, bool read, RequestorID requestor)
{
    enableDummy = false;
    onGoingDummy = true;
    startDummyMigrationTick = clockEdge(Cycles(1'000'000));
    const uint64_t TRANSFER_SIZE = 4096;
    std::cerr << "[TIME]: scheduling dummy migration at tick: " << startDummyMigrationTick << "\n";
    for(auto offset = 0; offset < pageBytes; offset += TRANSFER_SIZE) {
        // Compute addresses
        const Addr migration_addr = (page_num << pageShift) | offset;

        // Send functional read request to original memory
        Request::Flags flags = 0x0;
        PacketPtr pkt = nullptr;
        if (read) {
            pkt = createPacket(migration_addr, TRANSFER_SIZE, flags,
                                                requestor, true);
        } else {
            PacketPtr data_pkt = createPacket(migration_addr, TRANSFER_SIZE, flags,
                                                requestor, true);
            memIntr_0->functionalAccess(data_pkt);
            pkt = createPacket(migration_addr, TRANSFER_SIZE, flags,
                                                requestor, false);
            pkt->dataDynamic(data_pkt->data);
        }
        requestsToSchedule.insert(std::pair(startDummyMigrationTick, pkt));
        dummyMigrationInfo[pkt] = pkt->getAddr();
    }
    std::cerr << "[TIME]: dummyMigrationInfo size: " << dummyMigrationInfo.size() << "\n";
}

bool
IASUnit::handleDummyMigrationResponse(PacketPtr pkt) {
    if (dummyMigrationInfo.find(pkt) == dummyMigrationInfo.end()) {
        return false;
    }

    dummyMigrationInfo.erase(pkt);
    std::cerr << "remving from dummyMigrationInfo. size: " << dummyMigrationInfo.size() << "\n";

    if (dummyMigrationInfo.size() == 0) {
        const Tick elapsedTicks = curTick() - startDummyMigrationTick;
        std::cerr << "[TIME]: Operation finished in " << elapsedTicks << "\n";
        onGoingDummy = false;
    }
    return true;
}


IASUnit::IASUnitStats::IASUnitStats
    (statistics::Group *parent) : statistics::Group(parent),
    // Memory counters
    ADD_STAT(memReads_inst, statistics::units::Count::get(), 
        "Number of inst memory reads"),
    ADD_STAT(memReads_data, statistics::units::Count::get(), 
        "Number of data memory reads"),
    ADD_STAT(memReads_total, statistics::units::Count::get(), 
        "Number of total memory reads"),
    ADD_STAT(memWrites_data, statistics::units::Count::get(), 
        "Number of data memory writes"),
    ADD_STAT(memTotalAccesses, statistics::units::Count::get(), 
        "Number of total memory accesses"),
    // Memory latency
    ADD_STAT(memTotTicks, statistics::units::Count::get(),
        "Number of total ticks spent for memory accesses"),
    ADD_STAT(memTotSeconds, statistics::units::Second::get(),
        "Number of total seconds spent for memory accesses",
        memTotTicks / simFreq), 
    // TLB counters
    ADD_STAT(itlbHits, statistics::units::Count::get(),
        "Number of I-TLB hits"),
    ADD_STAT(itlbMisses, statistics::units::Count::get(),
        "Number of I-TLB misses"),
    ADD_STAT(itlbMissrate, statistics::units::Count::get(),
        "I-TLB missrate", itlbMisses / (itlbMisses + itlbHits)),
    ADD_STAT(dtlbHits, statistics::units::Count::get(),
        "Number of D-TLB hits"),
    ADD_STAT(dtlbMisses, statistics::units::Count::get(),
        "Number of D-TLB misses"),
    ADD_STAT(dtlbMissrate, statistics::units::Count::get(),
        "D-TLB missrate", dtlbMisses / (dtlbMisses + dtlbHits)),
    ADD_STAT(stlbHits, statistics::units::Count::get(),
        "Number of S-TLB hits"),
    ADD_STAT(stlbMisses, statistics::units::Count::get(),
        "Number of S-TLB misses"),
    ADD_STAT(stlbMissrate, statistics::units::Count::get(),
        "S-TLB missrate", stlbMisses / (stlbMisses + stlbHits)),
    // PWC counters
    ADD_STAT(pwcHits, statistics::units::Count::get(),
        "Number of PWC hits"),
    ADD_STAT(pwcMisses, statistics::units::Count::get(),
        "Number of PWC misses"),
    ADD_STAT(pwcAccesses, statistics::units::Count::get(),
        "Number of PWC accesses", pwcHits + pwcMisses),
    ADD_STAT(pwcMissrate, statistics::units::Count::get(),
        "Number of PWC accesses", pwcMisses / pwcAccesses),
    // Memory accesses counters
    ADD_STAT(memAccesses_0, statistics::units::Count::get(),
        "Number of times the translation requires 0 memory access"),
    ADD_STAT(memAccesses_1, statistics::units::Count::get(),
        "Number of times the translation requires 1 memory access"),
    ADD_STAT(memAccesses_2, statistics::units::Count::get(),
        "Number of times the translation requires 2 memory access"),
    ADD_STAT(memAccesses_3, statistics::units::Count::get(),
        "Number of times the translation requires 3 memory access"),
    ADD_STAT(translationMemTotalAccesses, statistics::units::Count::get(), 
        "Number of total memory accesses for translation"),
    ADD_STAT(translationMemAvgAccesses, statistics::units::Count::get(),
        "Average number of memory accesses for translation",
        (1*memAccesses_1 + 2*memAccesses_2 + 3*memAccesses_3) / (memAccesses_0 + memAccesses_1 + memAccesses_2 + memAccesses_3)),
    ADD_STAT(translationTotalCycles, statistics::units::Count::get(), 
        "Number of total cycles for translation"),
    ADD_STAT(translationTotalMemoryCycles, statistics::units::Count::get(),
        "Number of total cycles for memory during translation"),
    ADD_STAT(translationAvgMemoryCycles, statistics::units::Cycle::get(),
        "Average number of cycles for translation",
        translationTotalMemoryCycles / translationMemTotalAccesses),
    // Page faults
    ADD_STAT(numPageFaults, statistics::units::Count::get(),
        "Number of page faults"),
    // Hybrid memories
    ADD_STAT(numMigrations, statistics::units::Count::get(),
        "Number of migrated pages"),
    ADD_STAT(numDRAMEvictions, statistics::units::Count::get(),
        "Number of page eviction in DRAM device"),
    ADD_STAT(numFailedAccessesForOngoingMigration, statistics::units::Count::get(),
        "Number of packets that do not access to the new location for ongoing migration"),
    ADD_STAT(numFailedAccessesForMigrationToBeScheduled, statistics::units::Count::get(),
        "Number of migrations that cannot be addressed because a migration is in migrationQueue"),
    ADD_STAT(numFailedMigrationForPendingRequests, statistics::units::Count::get(),
        "Number of migrations that cannot be addressed because of some pending requests on the page"),
    ADD_STAT(numFailedEvictionForPendingRequests, statistics::units::Count::get(),
        "Number of evictions that cannot be addressed because of some pending requests on the page"),
    ADD_STAT(numReadsMigratedPage, statistics::units::Count::get(),
        "Number of reads to a migrated page"),
    ADD_STAT(numWritesMigratedPage, statistics::units::Count::get(),
        "Number of writes to a migrated page"),
    ADD_STAT(bytesReadMigratedPage, statistics::units::Count::get(),
        "Number of bytes read from a migrated page"),
    ADD_STAT(bytesWriteMigratedPage, statistics::units::Count::get(),
        "Number of bytes written to a migrated page"),
    ADD_STAT(migratedBytes, statistics::units::Count::get(),
        "Number of migrated bytes"),
    ADD_STAT(totMigrationCycles, statistics::units::Cycle::get(),
        "Total cycles for page migration"),
    ADD_STAT(numOSRmap, statistics::units::Cycle::get(),
        "Number of OS remappings after migration table full"),
    ADD_STAT(tagStoreHits, statistics::units::Count::get(),
        "Number of tagStore hits"),
    ADD_STAT(tagStoreMisses, statistics::units::Count::get(),
        "Number of tagStore misses"),
    ADD_STAT(tagStoreEvictions, statistics::units::Count::get(),
        "Number of tagStore evictions"),
    ADD_STAT(rowHits, statistics::units::Count::get(),
        "Number of row buffer hits"),
    ADD_STAT(rowMisses, statistics::units::Count::get(),
        "Number of row buffer misses"),
    ADD_STAT(numResetPeriods, statistics::units::Count::get(),
        "Number of reset periods"),
    ADD_STAT(totMigrationThresholds, statistics::units::Count::get(),
        "Sum of all the migration thresholds"),
    ADD_STAT(avgMigrationThreshold, statistics::units::Rate<
        statistics::units::Count, statistics::units::Count>::get(),
        "Average value of migration threshold"),
    ADD_STAT(migrationThresholdPerPeriod, statistics::units::Tick::get(),
             "Migration threshold per period"),
    ADD_STAT(numMigrationBlockedByOnGoing, statistics::units::Count::get(),
        "Number of migration blocked because too many ongoing migrations"),
    ADD_STAT(numRequests, statistics::units::Count::get(),
        "Number of recevied requests"),
    ADD_STAT(numResponses, statistics::units::Count::get(),
        "Number of sent responses"),
    ADD_STAT(numNonResponses, statistics::units::Count::get(),
        "Number of processed packets that do not need response (e.g., WriteDirty)"),
    ADD_STAT(pendingRequests, statistics::units::Count::get(),
        "Number of pending requests")
{}

void
IASUnit::IASUnitStats::regStats()
{
    using namespace statistics;

    avgMigrationThreshold.precision(2);
    avgMigrationThreshold = totMigrationThresholds / numResetPeriods;

    migrationThresholdPerPeriod
        .init(128)
        .flags(statistics::nozero | statistics::nonan);

}

} // namespace gem5
