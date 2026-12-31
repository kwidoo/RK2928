#!/usr/bin/env python3
"""compare_idb.py <dump: r104-nand dump B 0 16> <rkusb/idb_blkN.bin>: the ID block as 6.1 reads it against the
copy taken through the loader (64 sectors of 512 + 16 bytes; a page holds four of them)."""
import sys
d, i = (open(f, 'rb').read() for f in sys.argv[1:3])
bad = [k for k in range(len(i) // 528) if d[(k // 4) * 8192 + (k & 3) * 512:][:512] != i[k * 528:][:512]]
print('%d sectors, %d differ%s' % (len(i) // 528, len(bad), ': ' + str(bad) if bad else '')); sys.exit(bool(bad))
