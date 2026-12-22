# Step 2: read the whole 256 KB main flash twice. Reads only; writes nothing
# to the keyboard. Run from the folder where the two files should be saved.

init

echo "=== Read A: 0x08000000, 0x40000 bytes"
dump_image at32-flash-A.bin 0x08000000 0x40000

echo "=== Read B: 0x08000000, 0x40000 bytes"
dump_image at32-flash-B.bin 0x08000000 0x40000

# The user system data is 0x40 bytes, mirrored every 0x40 bytes, with a
# second mirrored block at 0x1FFFFA00. Reading the whole 1 KB keeps all of it.
# (The 2026-12-15 backup first read only 0x30 bytes and missed 0x1FFFF830.)
echo "=== User system data area (0x1FFFF800, 0x400 bytes)"
dump_image at32-usd.bin 0x1FFFF800 0x400

shutdown
