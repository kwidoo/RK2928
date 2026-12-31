"""Reads the record files of r104-nand-save: {(block, page): (state, corrected bits, bytes)}"""
import struct
STATE = ['good', 'corrected', 'erased', 'unreadable', 'error', 'suspect']
def records(f):
    d = open(f, 'rb').read(); o = 0; r = {}
    while o < len(d):
        m, b, p, s, n, l = struct.unpack_from('<6I', d, o); o += 24
        assert m == 0x504e3452 and o + l <= len(d), 'cut or damaged file at %d' % o
        r[b, p] = (s, n, d[o:o + l]); o += l
    return r
