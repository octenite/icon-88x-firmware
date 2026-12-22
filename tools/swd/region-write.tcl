# UB2 J6 write (research/UNIFIED-BOOTLOADER-PLAN.md 10.3): erase and write ONE
# region of main flash through J6, then read the whole flash back. Derived from
# tools/swd/app-write.tcl (proven live in M1b), at 200 kHz, for:
#   UB-L3  the vendor bootloader written over itself (0x08000000..0x08005FFF)
#   UB-L4  sector 0 erased on purpose (MODE erase), then written back
#   UB-L5  later: the unified bootloader and the application
#
# Run from the folder tools/swd/regionflash.py prepared (params.tcl,
# payload-head.bin, payload-tail.bin):
#   openocd -f interface... -f tools/swd/at32-regionwrite.cfg [-c "set DRYRUN 1"] -f tools/swd/region-write.tcl
#
# params.tcl sets: MODE (write | erase), START, END (the region, 2 KB
# aligned), TAIL_LEN (bytes written from START+0x800), S0 (what sector 0 must
# hold before: vendor | blank | either | any, where "any" is only for the whole-region
# recovery rewrite), HALT (where the reset halt must stop:
# vendor | any).
#
# Sequence: parameter guards -> connect under reset + reset halt -> device and
# sector guards -> sector-0 and flag guards -> full/USD read (before) ->
# [DRYRUN stops here] -> erase START..END -> [MODE write: tail, then the first
# sector LAST] -> full/USD read (after) -> reset run. Nothing is retried. Any
# error after the halt is reported by step name and the target is still reset.
#
# Hard limits, checked before the target is touched:
#   - the region lies inside 0x08000000..0x08037FFF (never the settings, the
#     flag page or anything above; never the user system data);
#   - MODE erase is allowed for sector 0 alone (0x08000000..0x080007FF);
#   - the payload files have exactly the announced sizes.
# Never added here (tools/swd/check_write_script.py refuses them): program,
# mass_erase, fap, protect, erase by sector number, write_bank, mww/mwh/mwb,
# load_image, write_memory, any user-system-data access other than a read.

source params.tcl
if {![info exists DRYRUN]} { set DRYRUN 0 }

# --- parameter guards (before touching the target) ---------------------------
proc abort {msg} { echo "ABORT: $msg"; shutdown error }
if {$MODE ne "write" && $MODE ne "erase"} { abort "MODE $MODE"; return }
if {$START % 0x800 != 0 || $END % 0x800 != 0 || $START < 0x08000000 || $END > 0x08038000 || $START >= $END} {
    abort "region $START..$END not 2 KB aligned inside 0x08000000..0x08038000"
    return
}
if {$MODE eq "erase" && ($START != 0x08000000 || $END != 0x08000800)} {
    abort "MODE erase is allowed for sector 0 alone"
    return
}
if {$S0 ne "vendor" && $S0 ne "blank" && $S0 ne "either" && $S0 ne "any"} { abort "S0 $S0"; return }
if {$S0 eq "any" && ($MODE ne "write" || $START != 0x08000000 || $END < 0x08006000)} {
    abort "S0 any is allowed only for a recovery rewrite from 0x08000000 covering at least the bootloader region"
    return
}
if {$HALT ne "vendor" && $HALT ne "any"} { abort "HALT $HALT"; return }
if {$MODE eq "write"} {
    if {$TAIL_LEN < 0 || $START + 0x800 + $TAIL_LEN > $END} { abort "tail of $TAIL_LEN bytes does not fit"; return }
    foreach {fname want} [list payload-head.bin 0x800 payload-tail.bin $TAIL_LEN] {
        if {![file exists $fname] || [file size $fname] != $want} { abort "$fname missing or not $want bytes"; return }
    }
    echo "=== payload files present: head 2048 bytes, tail $TAIL_LEN bytes"
}
set FIRST_SECTOR [expr {($START - 0x08000000) / 0x800}]
set LAST_SECTOR [expr {($END - 0x08000000) / 0x800 - 1}]
echo "=== MODE $MODE, region $START..$END, sectors $FIRST_SECTOR..$LAST_SECTOR, S0 $S0, HALT $HALT"

proc finish {rc} {
    echo "=== reset run"
    catch {reset run}
    if {$rc} { shutdown error } else { shutdown }
}

init
set step "reset halt"
set rc [catch {
    reset halt
    set pc [reg pc]
    echo "=== halted: $pc"
    if {$HALT eq "vendor" && ![regexp {0x08000264} $pc]} { error "not halted at the vendor reset vector 0x08000264" }

    set step "device and sector guards"
    flash probe 0
    set info [flash info 0 sectors]
    if {![regexp {#127: 0x0003f800 \(0x800 2kB\)} $info] || [regexp {#128:} $info]} {
        error "sector table is not 128 x 2 KB (unexpected device)"
    }
    echo "=== DBGMCU IDCODE [read_memory 0xE0042000 32 1]"
    for {set s $FIRST_SECTOR} {$s <= $LAST_SECTOR} {incr s} {
        set off [format "0x%08x" [expr {$s * 0x800}]]
        if {![regexp "#\\s*$s: $off \\(0x800 2kB\\) not protected" $info]} {
            error "sector $s at $off is not reported as an unprotected 2 KB sector"
        }
    }
    echo "=== sectors $FIRST_SECTOR..$LAST_SECTOR: unprotected, 2 KB each"

    set step "sector-0 and flag guards"
    set w [read_memory 0x08000000 32 2]
    set vendor [expr {[lindex $w 0] == 0x20002028 && [lindex $w 1] == 0x08000265}]
    set blank [expr {[lindex $w 0] == 0xFFFFFFFF && [lindex $w 1] == 0xFFFFFFFF}]
    if {$S0 eq "vendor" && !$vendor} { error "sector 0 vectors are $w, expected the vendor's 0x20002028 0x08000265" }
    if {$S0 eq "blank" && !$blank} { error "sector 0 vectors are $w, expected blank" }
    if {$S0 eq "either" && !($vendor || $blank)} { error "sector 0 vectors are $w: neither the vendor's nor blank" }
    # S0 any: recovery after a write that stopped inside sector 0; any content accepted
    set flag [read_memory 0x0803E800 16 1]
    # A recovery (S0 any) accepts any flag: a failed update test can leave
    # 0x0002 or 0xFFFF, and the flag page is outside every region anyway.
    if {$flag != 1 && $S0 ne "any"} { error "update flag at 0x0803E800 is $flag, expected 0x0001" }
    echo "=== sector 0 vectors $w as required ($S0); update flag $flag"

    set step "read before"
    dump_image full-before.bin 0x08000000 0x40000
    dump_image usd-before.bin 0x1FFFF800 0x400
} err]
if {$rc} {
    echo "ERROR at step '$step': $err"
    finish 1
    return
}
if {$DRYRUN} {
    echo "=== DRY RUN: guards passed, nothing erased or written"
    finish 0
    return
}

set rc [catch {
    set step "erase $START..$END"
    echo "=== [flash erase_address $START [expr {$END - $START}]]"
    if {$MODE eq "write"} {
        if {$TAIL_LEN > 0} {
            set step "write tail (from [format 0x%08x [expr {$START + 0x800}]])"
            echo "=== [flash write_image payload-tail.bin [expr {$START + 0x800}] bin]"
        }
        set step "write head (the first sector) last"
        echo "=== [flash write_image payload-head.bin $START bin]"
    }
    set step "read after"
    dump_image full-after.bin 0x08000000 0x40000
    dump_image usd-after.bin 0x1FFFF800 0x400
} err]
if {$rc} {
    echo "ERROR at step '$step': $err"
    finish 1
    return
}
echo "=== done; now run: tools/swd/regionflash.py check <this folder>"
finish 0
