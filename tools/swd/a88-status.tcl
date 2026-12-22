# a88 engine (research/FLASH-TOOL-PLAN.md, T1): the chip's identity and its
# protection status. Reads only; writes nothing to the keyboard. Use with
# at32-readonly.cfg (no flash bank, no reset, no halt). Checked by
# tools/swd/check_readonly.py. Each read is caught, so a failed read prints
# FAILED and the script still reaches shutdown.

init

echo "=== A88 DEBUG_IDCODE"
if {[catch {echo [mdw 0xE0042000]} e]} {echo "FAILED: $e"}

echo "=== A88 FLASH_USD"
if {[catch {echo [mdw 0x4002201C]} e]} {echo "FAILED: $e"}

echo "=== A88 FLASH_EPPS"
if {[catch {echo [mdw 0x40022020]} e]} {echo "FAILED: $e"}

echo "=== A88 SLIB_STS0"
if {[catch {echo [mdw 0x400220CC]} e]} {echo "FAILED: $e"}

echo "=== A88 SLIB_STS1"
if {[catch {echo [mdw 0x400220D0]} e]} {echo "FAILED: $e"}

echo "=== A88 SYSAREA"
if {[catch {echo [mdw 0x1FFFF7E0 8]} e]} {echo "FAILED: $e"}

echo "=== A88 END"
shutdown
