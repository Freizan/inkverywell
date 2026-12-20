#!/usr/bin/env python3
"""Resolves Alpine packages plus their dependencies from APKINDEX files,
skipping what the minirootfs already has. Prints one repo/name-version per
line, where repo comes from the index's file name (APKINDEX.main gives main).
With --with-checksum the C: package checksum follows after a tab.
Several indexes go in one argument, separated by commas. With --exact it
prints only the packages named, without dependencies.
Usage: apkdeps.py [--exact] [--with-checksum] APKINDEX[,APKINDEX...] package..."""
import base64
import sys

args = sys.argv[1:]
exact = with_checksum = False
while args and args[0].startswith('--'):
    opt = args.pop(0)
    if opt == '--exact':
        exact = True
    elif opt == '--with-checksum':
        with_checksum = True
    else:
        sys.exit(f"apkdeps.py: unknown option {opt}")
if len(args) < 2:
    sys.exit("usage: apkdeps.py [--exact] [--with-checksum] APKINDEX[,APKINDEX...] package...")
idx, wanted = args[0], args[1:]
pkgs, provides = {}, {}
for path in idx.split(','):
    repo = path.rsplit('.', 1)[-1]
    for block in open(path).read().split('\n\n'):
        f = {}
        for line in block.splitlines():
            if len(line) > 2 and line[1] == ':':
                f.setdefault(line[0], line[2:])
        if 'P' not in f or f['P'] in pkgs:
            continue
        f['repo'] = repo
        pkgs[f['P']] = f
        provides[f['P']] = f['P']
        for p in f.get('p', '').split():
            provides.setdefault(p.split('=')[0], f['P'])
base = set('alpine-baselayout alpine-baselayout-data alpine-keys alpine-release apk-tools busybox busybox-binsh ca-certificates-bundle libapk libcrypto3 libssl3 musl musl-utils scanelf ssl_client zlib'.split())
seen, out = set(base), []


def render(f):
    name = f['repo'] + '/' + f['P'] + '-' + f['V']
    ck = f.get('C', '')
    if ck.startswith('Q1'):
        # Validate that the index checksum is well-formed base64 SHA1.
        try:
            if len(base64.b64decode(ck[2:], validate=True)) != 20:
                raise ValueError
        except Exception:
            sys.exit(f"apkdeps.py: bad checksum for {f['P']}: {ck}")
    return name + ('\t' + ck if with_checksum else '')


def add(name):
    name = name.split('=')[0].split('>')[0].split('<')[0].split('~')[0]
    if name.startswith('!'):
        return
    p = provides.get(name)
    if not p or p in seen:
        return
    seen.add(p)
    for d in pkgs[p].get('D', '').split():
        add(d)
    out.append(render(pkgs[p]))


if exact:
    for w in wanted:
        if w not in pkgs:
            sys.exit(f"apkdeps.py: package {w} not found in {idx}")
        out.append(render(pkgs[w]))
else:
    for w in wanted:
        add(w)
print('\n'.join(out))
