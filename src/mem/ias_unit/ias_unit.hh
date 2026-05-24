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

#ifndef __IAS_UNIT_HH__
#define __IAS_UNIT_HH__

#include <queue>
#include <vector>

#include "mem/ias_unit/memory_state.hh"
#include "mem/ias_unit/pagewalker_cache.hh"
#include "mem/ias_unit/translation_cache.hh"
#include "mem/ias_unit/tlb.hh"

#include "base/types.hh"
#include "cpu/base.hh"
#include "mem/cache/cache.hh"
#include "mem/packet.hh"
#include "mem/port.hh"
#include "mem/cache/base.hh"
#include "params/IASUnit.hh"
#include "sim/clocked_object.hh"

namespace gem5
{

class DRAMInterface;

class IASUnit : public ClockedObject
{
private:
    /**
    * Cache-side port used to receive request from last-level-cache
    */
    class CPUSidePort : public ResponsePort 
    {
      public:
        IASUnit* owner;
        PortID index;
        bool needRetry; // The port needs to send a retry request
        
      public:
        CPUSidePort(const std::string& name, IASUnit* owner, PortID idx) :
          ResponsePort(name), owner(owner), index(idx), needRetry(false) {}
      
      protected:
        AddrRangeList getAddrRanges() const override;
        Tick recvAtomic(PacketPtr pkt) override;
        void recvRespRetry() override;
        void recvFunctional(PacketPtr pkt) override;
        bool recvTimingReq(PacketPtr pkt) override;
    };

    /**
    * Memory side port used to send request to the memory controller
    */
    class MemSidePort : public RequestPort
    {
      private:
        IASUnit* owner;
        PortID index;
      
      public:
        MemSidePort(const std::string& name, IASUnit* owner, PortID idx) :
          RequestPort(name), owner(owner), index(idx) {}
        
      protected:
        bool recvTimingResp(PacketPtr pkt) override;
        void recvReqRetry() override;
        void recvRangeChange() override;

        bool isSnooping() const override { return true; }

        void recvTimingSnoopReq(PacketPtr pkt) override;

    };

    /**
     * IASUnitSenderState used to save the port id of the object sending 
     * a request. 
     */
    class IASUnitSenderState : public Packet::SenderState
    {
      public:
        IASUnitSenderState() = delete;
        IASUnitSenderState(const IASUnitSenderState&) = delete;
        IASUnitSenderState(IASUnitSenderState&&) = delete;

        IASUnitSenderState(CPUSidePort* reqPort) :
            Packet::SenderState(), cpuPort(reqPort) {}
        CPUSidePort* getCPUPort() { return cpuPort; }

      private:
        CPUSidePort* cpuPort;
    };
  
  private:
  enum class HybridMigrationPolicy {
    ALL,        // Migrate page after every access
    THRESHOLD,  // Migrate page only if the number of access is above threshold
    RBL,        // Migrate page based on row-buffer locality
  };
  HybridMigrationPolicy hybridMigrationPolicy;

  enum class HybridMemoryOrganization {
    HIERARCHY,  // Hierarchical organization (DRAM cache + NVM memory)
    FLAT,       // Flat organization (NVM memory + DRAM memory)
    DEVAS,      // DeVAS organization (optimized flat) 
  };
  HybridMemoryOrganization hybridMemoryOrganization;

  enum class MemInterface {
    INTR_0,     // Interface n. 0
    INTR_1,     // Interface n. 1
  };

  struct HybridStatsPeriod {
    uint64_t n_migrations = 0;
    uint64_t n_dram_bytes_read = 0;
    uint64_t n_dram_bytes_write = 0;
    bool last_was_increment = true;
    int64_t last_net_benefit = 0;
  };
  HybridStatsPeriod hybridStatsPeriod;

  Cycles getMigrationLatencyCycles() {
    if (pageShift == 12) {
      return Cycles(7'230);
    } else if (pageShift == 21) {
      return Cycles(3'677'597);
    }
    std::cerr << "Invalid page shift: " << pageShift << "\n";
    return Cycles(0);
  }

  int64_t getMigrationLatencyTicks() {
    if (pageShift == 12) {
      return 2'008'350;
    } else if (pageShift == 21) {
      return 1'021'554'830;
    }
    std::cerr << "Invalid page shift: " << pageShift << "\n";
    return 0;
  }

  public:
    PARAMS(IASUnit);
    IASUnit(const Params &); 
    ~IASUnit();

    Tick sendAtomic(PacketPtr pkt);
    bool sendRequest(PacketPtr pkt, bool timing);
    bool sendResponse(PacketPtr pkt);

    void scheduleRequest(PacketPtr pkt);
    void tryScheduleRequest();
    void scheduleResponse(PacketPtr pkt); 

    Port& getPort(const std::string& port_name,
        PortID idx=InvalidPortID) override;

  protected:
    std::vector<CPUSidePort*> cpuPorts;
    std::vector<MemSidePort*> memPorts;

  private:
    void updateMemoryState(const Addr ias_addr, const MemInterface intr);

    void sendRangeChange(PortID index);
    AddrRangeList getAddrRanges(PortID index); 
    
    void forwardRequest();
    void forwardResponse();

    uint64_t latencyRequest;
    uint64_t latencyResponse;
    uint64_t latencyMemAccess;

    const uint64_t PKT_SIZE;
    const uint64_t BURST_SIZE;
    const uint64_t CACHE_BLK_SIZE = 64;
    const uint64_t MAX_N_MIGRATIONS = -1;
    const uint64_t MIN_CPU_INSTRUCTIONS = 100;
    const uint64_t MIGRATION_TABLE_ENTRY_SIZE = 8; // Bytes
    const uint64_t TAG_ENTRY_SIZE = 4;  // Bytes
    uint64_t INSTRUCTION_LOG = 100;

    // Pointer to CPU (only O3 cpu)
    BaseCPU *cpu;

    // Pointer to PIPT caches
    Cache* cacheL1I;
    Cache* cacheL1D;
    Cache* cacheL2;
    Cache* cacheL3;

    // Address translation configuration
    Addr pageShift;
    Addr pageBytes;

    // TLBs (Level 1)
    bool use_tlb;
    uint64_t itlb_lat;
    IASTLB* ITLB;
    uint64_t dtlb_lat;
    IASTLB* DTLB;

    // TLB (Level 2)
    bool use_stlb;
    uint64_t stlb_lat;
    IASTLB* STLB;

    // Translation cache
    bool use_tc;
    uint64_t tc_lat;
    IASTranslationCache* tc;

    // Pagewalker cache
    bool use_pwc;
    uint64_t pwc_lat;
    IASPagewalkerCache* pwc;

    // Hybrid memory
    bool use_hybrid_mem;
    int64_t migrationThreshold;
    const bool useAdaptiveMigrationThreshold;
    const uint64_t migrationResetPeriod;
    uint64_t nextMigrationReset;
    const bool freeMigration;
    const uint64_t secondMemoryAddress;
    std::map<Addr, Addr> functionalMigrationTable;
    std::map<Addr, Addr> invertedMigrationTable; // Used to restore old migrations
    const uint64_t migrationTableSize;  // Number of entries in the migration table
    uint64_t currentMigrationTableSize; // Number of current entries in the migration table
    std::list<Addr> migrationTableLRU;  // List to handle LRU migration table eviction
    std::map<Addr, Addr> tmpInvertedMigrationTable; // Used to track ongoing migrations (new_page -> old_page)
    std::map<Addr, Addr> tmpMigrationTable;         // Used to track ongoing migrations (old_page -> new_page)
    IASCacheLRU *tagStore;
    std::set<Addr> ongoingMigrationsAddr;     // Store the address (the new address)
    std::map<Addr, Addr> migrationQueue;      // Pages that need to be migrated (key: page, val: addr)
    std::map<Addr, int64_t> physicalPageCounter;
    void resetPhysicalPageCounter();
    void printPhysicalPageCounter();
    void printOnGoingMigrations();
    void printMigrationQueue();
    void checkMigrationReset();
    void cleanHybridStatsPeriod();
    void updateMigrationThreshold();

    // Migration related options
    const uint64_t tag_store_lat;
    const uint64_t tag_store_assoc;
    const uint64_t page_counters_lat;
    const uint64_t migration_table_lat;
    const uint64_t os_rmap_lat;
    const uint64_t MAX_ONGOING_MIGRATIONS;

    memory::DRAMInterface *memIntr_0;
    memory::DRAMInterface *memIntr_1;
    MemoryState *memoryStateIntr_0;
    MemoryState *memoryStateIntr_1;

    // Debug
    std::set<Addr> pendingAddresses;

public:
    // Debug
    std::map<PacketPtr, Addr> dummyMigrationInfo;
    Tick startDummyMigrationTick;
    bool enableDummy = false;
    bool onGoingDummy = false;
    void dummyMigration(const Addr page, bool read, RequestorID requestor);
    bool handleDummyMigrationResponse(PacketPtr pkt);

private:
    // Hybrid memory migration
    bool isMigratedPage(const Addr addr);
    void updateAddressIfOngoingMigration(PacketPtr pkt);
    bool isBlockedByMigrationQueue(const Addr addr);
    void updateAddressBlockedPackets(const Addr old_addr, const Addr new_addr);
    bool checkPendingRequestsOnPage(const Addr addr);
    bool addrIsInMigrationQueue(const Addr addr);
    bool isOngoingPageMigration(const Addr addr);
    bool isOngoingPageMigration_oldAddress(const Addr addr);
    bool isOngoingAddrMigration(const Addr addr);
    bool isBlockedByMigration(const Addr addr);
    bool checkPageMigration(const PacketPtr pkt);
    bool checkPageMigrationALL(const Addr addr);
    bool checkPageMigrationTHRESHOLD(const Addr addr, const bool is_write);
    bool checkPageMigrationRBL(const Addr addr);
    bool doPageMigration(PacketPtr pkt, uint64_t& migration_latency);
    bool doPageEviction(PacketPtr pkt, uint64_t& eviction_latency, Addr* victim_page_num=nullptr);
    void tryFinishMigration(PacketPtr pkt);
    void updateMigrationTableStatus(PacketPtr pkt, uint64_t& migration_latency);
    void updateMigrationTableLRU(const Addr old_page_num);
    void printMigrationTable();

    // Hanfling of timing requests/responses
    std::queue<PacketPtr> requestQueue;
    std::multimap<Tick, PacketPtr> requestsToSchedule;
    std::queue<PacketPtr> responseQueue;
    EventFunctionWrapper forwardRequestEvent;
    EventFunctionWrapper forwardResponseEvent;

    // Helper methods
    PacketPtr createPacket(Addr addr, int size, Request::Flags flags,
                            RequestorID id, bool is_read);
    uint64_t getObjectCyclesFromGlobalCycles(const uint64_t cycles_global);
    void updateStatsRecvRequest(PacketPtr pkt);
    void updateStatsTranslationMemoryAccesses(const uint64_t nMemAcc);
    uint64_t get_mask(const uint64_t len) { return (1 << len) - 1; }
    Addr getSecondaryPageFromPrimaryPage(const Addr primary_page);
    Addr getPrimaryPageFromSecondaryPage(const Addr secondary_page);
    Addr getVictimPageMigrationTable();
    void flushCaches(const Addr victim_page_number);
  
  public:
    // Public becase it needs to be called from MemoryInterface object
    void updatePhysicalPageCounter(const Addr addr, const bool is_read, const bool* is_row_hit=nullptr);
    void removePendingAddress(const PacketPtr pkt);

  public:
    /*
     * Allowing a 03CPU to connect with the IASUnit object 
    */
    void setCPU(BaseCPU* _cpu);

    /*
    * Allowing the external objects to lookup the migration table
    */
    bool lookupMigrationTable(const Addr page_number, Addr& new_page_number);
    bool lookupMigrationTable(const Addr page_number);

    // Getters
    Addr getPageShift() const { return pageShift; }
    Addr getPageBytes() const { return pageBytes; }
  
  protected:
    struct IASUnitStats : public statistics::Group
    {
        IASUnitStats(statistics::Group *parent);
        void regStats() override;
        // Memory counters
        statistics::Scalar memReads_inst;
        statistics::Scalar memReads_data;
        statistics::Scalar memReads_total;
        statistics::Scalar memWrites_data;
        statistics::Scalar memTotalAccesses;
        // Memory latency
        statistics::Scalar memTotTicks;
        statistics::Formula memTotSeconds;
        // TLB counters
        statistics::Scalar itlbHits;
        statistics::Scalar itlbMisses;
        statistics::Formula itlbMissrate;
        statistics::Scalar dtlbHits;
        statistics::Scalar dtlbMisses;
        statistics::Formula dtlbMissrate;
        statistics::Scalar stlbHits;
        statistics::Scalar stlbMisses;
        statistics::Formula stlbMissrate;
        // PWC Counters
        statistics::Scalar pwcHits;
        statistics::Scalar pwcMisses;
        statistics::Formula pwcAccesses;
        statistics::Formula pwcMissrate;
        // Memory access counters
        statistics::Scalar memAccesses_0;
        statistics::Scalar memAccesses_1;
        statistics::Scalar memAccesses_2;
        statistics::Scalar memAccesses_3;
        statistics::Scalar translationMemTotalAccesses;
        statistics::Formula translationMemAvgAccesses;
        statistics::Scalar translationTotalCycles;
        statistics::Scalar translationTotalMemoryCycles;
        statistics::Formula translationAvgMemoryCycles;
        // Page faults
        statistics::Scalar numPageFaults;
        // Hybrid memories
        statistics::Scalar numMigrations;
        statistics::Scalar numDRAMEvictions;
        statistics::Scalar numFailedAccessesForOngoingMigration;
        statistics::Scalar numFailedAccessesForMigrationToBeScheduled;
        statistics::Scalar numFailedMigrationForPendingRequests;
        statistics::Scalar numFailedEvictionForPendingRequests;
        statistics::Scalar numReadsMigratedPage;
        statistics::Scalar numWritesMigratedPage;
        statistics::Scalar bytesReadMigratedPage;
        statistics::Scalar bytesWriteMigratedPage;
        statistics::Scalar migratedBytes;
        statistics::Scalar totMigrationCycles;
        statistics::Scalar numOSRmap;
        statistics::Scalar tagStoreHits;
        statistics::Scalar tagStoreMisses;
        statistics::Scalar tagStoreEvictions;
        statistics::Scalar rowHits;
        statistics::Scalar rowMisses;
        statistics::Scalar numResetPeriods;
        statistics::Scalar totMigrationThresholds;
        statistics::Formula avgMigrationThreshold;
        statistics::Histogram migrationThresholdPerPeriod;
        statistics::Scalar numMigrationBlockedByOnGoing;
        // Debug
        statistics::Scalar numRequests;
        statistics::Scalar numResponses;
        statistics::Scalar numNonResponses;
        statistics::Scalar pendingRequests;
    } stats;
};

} // namespace gem5

#endif  // __IAS_UNIT_HH__
