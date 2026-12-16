#!/usr/bin/env python3
"""Check all JSON files in generated_queries_json/ for relations that have
duplicate domain values within their attribute_domains list.

If duplicates exist, column naming in json_to_sql.py becomes ambiguous
(domain value alone cannot identify which attribute was used in a join).
"""
import json
import glob
import os

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
JSON_DIR   = os.path.join(os.path.dirname(SCRIPT_DIR), 'generated_queries_json')

found = False
for path in sorted(glob.glob(os.path.join(JSON_DIR, '*.json'))):
    data = json.load(open(path))
    for r in data['relations']:
        domains = r['attribute_domains']
        if len(domains) != len(set(domains)):
            print(f'{os.path.basename(path)}: {r["name"]} has duplicate domains: {domains}')
            found = True

if not found:
    print('No duplicate domains found.')
