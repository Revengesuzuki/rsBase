#!/usr/bin/env python3
# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# A net trained with "heads_only" differs from its start net only in the header and in the output layers. This keeps
# those few kilobytes as text, so that the 24 MB of the feature transformer do not have to be stored again.
#   net_heads.py split <start.rsnnue> <new.rsnnue>              prints the text
#   net_heads.py join  <start.rsnnue> <text file> <out.rsnnue>  builds the new net from it
import base64, hashlib, struct, sys, zlib

INPUTS, PSQT_BUCKETS = 22528, 8


def parts(net):
    magic, version = struct.unpack_from('<II', net)
    head = 8 if version == 1 else 12 if version == 2 else 16
    dim = 256 if version == 1 else struct.unpack_from('<I', net, 8)[0]
    body = INPUTS * dim * 2 + dim * 2 + INPUTS * PSQT_BUCKETS * 4
    return net[:head], net[head:head + body], net[head + body:]


def main():
    start = open(sys.argv[2], 'rb').read()
    if sys.argv[1] == 'split':
        new = open(sys.argv[3], 'rb').read()
        head, body, tail = parts(new)
        if body != parts(start)[1]:
            sys.exit('the feature transformer differs from the start net')
        data = zlib.compress(struct.pack('<I', len(head)) + head + tail, 9)
        print(hashlib.sha256(new).hexdigest(), base64.b64encode(data).decode())
    else:
        digest, text = open(sys.argv[3]).read().split()
        data = zlib.decompress(base64.b64decode(text))
        n = 4 + struct.unpack_from('<I', data)[0]
        new = data[4:n] + parts(start)[1] + data[n:]
        if hashlib.sha256(new).hexdigest() != digest:
            sys.exit('wrong start net or damaged text')
        open(sys.argv[4], 'wb').write(new)


main()
