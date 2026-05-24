import m5.objects

def config_mmu(cpus, system, options):
    for i, cpu in enumerate(cpus):
        # D-TLB
        cpu.mmu.dtb.size = options.dtb_size
        cpu.mmu.dtb.access_latency = options.dtb_lat
        
        # I-TLB
        cpu.mmu.itb.size = options.itb_size
        cpu.mmu.itb.access_latency = options.itb_lat
        
        # L2-TLB
        if not options.no_stb:
            cpu.mmu.stb = m5.objects.RiscvTLB(
                entry_type = 'unified',
                size = options.stb_size,
                access_latency = options.stb_lat,
                transcache_latency = options.transcache_lat,
                transcache_l1_size = options.transcache_l1_size,
                transcache_l2_size = options.transcache_l2_size
            )
            # Connect L1 and L2 TLB
            cpu.mmu.dtb.next_level = cpu.mmu.stb
            cpu.mmu.itb.next_level = cpu.mmu.stb

            # Connect L2 TLB to page walker
            cpu.mmu.connectWalkerPortsSTB(
                system.l2bus[i].cpu_side_ports
            )