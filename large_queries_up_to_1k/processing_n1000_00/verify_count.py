#!/usr/bin/env python3
"""Independent cross-check for yannakakis_count.cpp.

Same inputs, same answer, deliberately different implementation: regex parsing,
dict-based union-find, dict-keyed count messages, and Python's native big integers.

usage: verify_count.py <query.sql> <tree.txt|--tree-from-query> <data_dir>
"""
import csv
import re
import sys
from collections import defaultdict


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__.strip())
    qpath, tpath, ddir = sys.argv[1:4]

    text = open(qpath).read()
    rels = re.findall(r'\b(?:FROM|JOIN)\s+(\w+)', text, re.I)
    conds = re.findall(r'(\w+)\.(\w+)\s*=\s*(\w+)\.(\w+)', text)
    relset = set(rels)
    assert len(rels) == len(relset), "relation listed twice"

    # union-find over (rel, col)
    par = {}

    def find(x):
        root = x
        while par.setdefault(root, root) != root:
            root = par[root]
        while par[x] != root:
            par[x], x = root, par[x]
        return root

    for a, ca, b, cb in conds:
        assert a in relset and b in relset, "condition on unknown relation"
        par[find((a, ca))] = find((b, cb))

    var = {x: find(x) for x in par}                 # (rel,col) -> class root
    bag = defaultdict(dict)                         # rel -> {class: col}
    for (r, c), v in var.items():
        assert v not in bag[r], f"{r} has two columns in one variable class"
        bag[r][v] = c

    # tree: child -> parent
    parent = {}
    if tpath == '--tree-from-query':
        adj = defaultdict(list)
        pairs = set()
        for a, _, b, _ in conds:
            key = tuple(sorted((a, b)))
            assert a != b and key not in pairs, "query graph not a simple tree"
            pairs.add(key)
            adj[a].append(b)
            adj[b].append(a)
        assert len(conds) == len(rels) - 1, "query graph edge count wrong for a tree"
        root, todo = rels[0], [rels[0]]
        seen = {root}
        while todo:
            u = todo.pop()
            for v in adj[u]:
                if v not in seen:
                    seen.add(v)
                    parent[v] = u
                    todo.append(v)
        assert len(seen) == len(rels), "query graph disconnected"
    else:
        root = None
        for line in open(tpath):
            m = re.search(r'root=(\w+)', line)
            if '===' in line:
                if m:
                    root = m.group(1)
                continue
            m = re.match(r'\s*(\w+) -> (\w+)', line)
            if m:
                assert m.group(1) not in parent, "two parents for " + m.group(1)
                parent[m.group(1)] = m.group(2)
        implied = relset - set(parent)
        assert implied == {root}, f"root mismatch: header {root}, edges imply {implied}"

    assert set(parent) | {root} == relset, "tree nodes != query relations"
    children = defaultdict(list)
    for c, p in parent.items():
        children[p].append(c)
    order = [root]
    for u in order:
        order.extend(children[u])
    assert len(order) == len(rels), "tree disconnected or cyclic"

    # join-tree validity: single shared variable per edge + running intersection
    upvar = {}
    for c, p in parent.items():
        shared = bag[c].keys() & bag[p].keys()
        assert len(shared) == 1, f"edge {c}->{p} shares {len(shared)} variables"
        upvar[c] = next(iter(shared))
    for v in {w for r in bag for w in bag[r]}:
        members = {r for r in bag if v in bag[r]}
        tops = [r for r in members if r == root or parent[r] not in members]
        assert len(tops) == 1, "running intersection property violated"

    # load needed columns
    data = {}                                       # rel -> {col: [values]}
    for r in relset:
        cols = list(bag[r].values())
        with open(f'{ddir}/{r}.csv', newline='') as f:
            rd = csv.reader(f)
            hdr = next(rd)
            pos = {c: hdr.index(c) for c in cols}
            colv = {c: [] for c in cols}
            for row in rd:
                for c in cols:
                    colv[c].append(int(row[pos[c]]))
        data[r] = colv

    # bottom-up count aggregation
    S = {}
    total = 0
    for u in reversed(order):
        nrows = len(next(iter(data[u].values()))) if data[u] else 0
        w = [1] * nrows
        for c in children[u]:
            Sc = S.pop(c)
            vals = data[u][bag[u][upvar[c]]]
            for i in range(nrows):
                if w[i]:
                    w[i] *= Sc.get(vals[i], 0)
        if u == root:
            total = sum(w)
        else:
            vals = data[u][bag[u][upvar[u]]]
            d = defaultdict(int)
            for i in range(nrows):
                if w[i]:
                    d[vals[i]] += w[i]
            S[u] = d

    print(f'COUNT={total}')
    print(f'digits={len(str(total))}')


if __name__ == '__main__':
    main()
