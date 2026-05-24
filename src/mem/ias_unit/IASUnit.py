# Copyright (c) 2023 University of Siena
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions are
# met: redistributions of source code must retain the above copyright
# notice, this list of conditions and the following disclaimer;
# redistributions in binary form must reproduce the above copyright
# notice, this list of conditions and the following disclaimer in the
# documentation and/or other materials provided with the distribution;
# neither the name of the copyright holders nor the names of its
# contributors may be used to endorse or promote products derived from
# this software without specific prior written permission.
#
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
# "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
# LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
# A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
# OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
# SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
# LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
# DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
# THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
# (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
# OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
#
# author: Mirco Mannino

import sys

from m5.params import *
from m5.objects.ClockedObject import ClockedObject
from m5.objects.Cache import Cache
from m5.objects.DRAMInterface import DRAMInterface
from m5.proxy import Parent

class IASUnit(ClockedObject):
    type = 'IASUnit'
    cxx_header = 'mem/ias_unit/ias_unit.hh'
    cxx_class = 'gem5::IASUnit'

    # Ports for system interconnection
    cpu_side_ports = VectorResponsePort("CPU side port, receives requests"\
        " from the LLC cache and system ports")
    mem_side_ports = VectorRequestPort("Mem side port, sends requests"\
        " to the memory")

    latency_request = Param.UInt64(0, "Latency to forward the requests"\
        " to the memory controller")
    latency_response = Param.UInt64(0, "Latency to forward the response"\
        " to the cache")
    latency_mem_access = Param.UInt64(0, "Latency of a single memory access")
    pkt_size = Param.UInt64(4096, "Packet size for page migration")

    # Cache objects
    cache_l1i = Param.Cache("L1 I-Cache")
    cache_l1d = Param.Cache("L1 D-Cache")
    cache_l2 = Param.Cache("L2 Cache")
    cache_l3 = Param.Cache("L3 Cache")

    # Address translation options
    page_shift = Param.UInt64(12, "Page shift for physical page allocation."\
        " default=12 (4KB pages)")

    # TLB options)
    use_tlb = Param.Bool("Flag to enable IASUnit TLB")
    use_stlb = Param.Bool("Flag to enable IASUnit 2-level TLB")
    itlb_size = Param.UInt64(0, "I-TLB number of entries")
    dtlb_size = Param.UInt64(0, "D-TLB number of entries")
    stlb_size = Param.UInt64(0, "S-TLB number of entries")
    itlb_assoc = Param.UInt64(1, "I-TLB associativity")
    dtlb_assoc = Param.UInt64(1, "D-TLB associativity")
    stlb_assoc = Param.UInt64(1, "S-TLB associativity")
    dtlb_lat = Param.UInt64(0, "L1-TLB access latency")
    stlb_lat = Param.UInt64(0, "L2-TLB access latency")

    # Translation cache options
    use_tc = Param.Bool("Flag to enable IASUnit translation cache")
    tc_size = Param.UInt64(0, "Translation cache number of entries")
    tc_assoc = Param.UInt64(1, "Translation cache associativity")
    tc_lat = Param.UInt64(0, "Translation cache access latency")

    # Pagewalker cache options
    use_pwc = Param.Bool("Flag to enable IASUnit pagewalker cache")
    pwc_size = Param.MemorySize("8kB", "Pagewalker cache size (Bytes)")
    pwc_assoc = Param.UInt64(1, "Pagewalker cache associativity")
    pwc_lat = Param.UInt64(0, "Pagewalker cache access latency")

    # Physical memory options
    phys_mem_size_0 = Param.MemorySize("Size of physical memory (primary)")
    phys_mem_size_1 = Param.MemorySize("Size of physical memory (secondary)")

    # Hybrid memory options
    use_hybrid_mem = Param.Bool(False, "Enable hybrid memory")
    mem_intr_0 = Param.DRAMInterface("Memory interface n. 0")
    mem_intr_1 = Param.DRAMInterface("Memory interface n. 1")
    hybrid_migration_policy = Param.String("threshold", "Migration Policy")
    hybrid_memory_organization = Param.String("devas", "Memory organization")
    second_memory_address = Param.MemorySize("16GB", "Start address of second memory")
    free_migration = Param.Bool(False, "Zero migration latency. Only for debug ")
    max_number_migrations = Param.Int(-1, "Maximum number of migrations. Ignored if -1")
    migration_threshold = Param.UInt64(50, "Number of accesses for migration")
    use_adaptive_migration_threshold = Param.Bool(False, "Enable adaptive migration threshold")
    migration_reset_period = Param.Cycles(10**8, "Resetting migration counters period (cycles)")

    # Migration related structures
    migration_table_size = Param.MemorySize("256kB", "Size of migration table (used only in FLAT)")

    # Migration related latencies
    tag_store_lat = Param.UInt64(0, "Tag store latency")
    tag_store_assoc = Param.UInt64(4, "Associativity of tag store")
    page_counters_lat = Param.UInt64(0, "Page counters latency")
    migration_table_lat = Param.UInt64(0, "Migration Table latency")
    os_rmap_lat = Param.UInt64(4000, "OS reverse mapping latency")
