#!/usr/bin/env bash
# JSON -> binary -> JSON round trip through lvl_convert is stable, and PNG exports are written.
set -euo pipefail
CONVERT="$(realpath "$1")"
INPUT="$(realpath "$2")"
cd "${TEST_TMPDIR:-$(mktemp -d)}"
"${CONVERT}" "${INPUT}" a.json --memory=128
"${CONVERT}" a.json b.lvlb --memory=128
"${CONVERT}" b.lvlb c.json --memory=128
cmp a.json c.json || { echo "FAIL: JSON -> binary -> JSON changed the file"; diff a.json c.json | head; exit 1; }
"${CONVERT}" b.lvlb --info --memory=128 | tee info.txt
grep -q "layer: ground" info.txt
grep -q "1 portals, 1 markers, 1 path graphs (2 nodes, 1 edges)" info.txt
"${CONVERT}" b.lvlb --png map.png --ppc 4 --season winter --objects --memory=128
"${CONVERT}" b.lvlb --minimap mini.png --size 64 --memory=128
[[ -s map.png && -s mini.png ]] || { echo "FAIL: exports missing"; exit 1; }
# Errors are reported, not fatal
if "${CONVERT}" missing.json out.json --memory=128 2>err.txt; then echo "FAIL: missing input accepted"; exit 1; fi
grep -q "error:" err.txt
# A project's levels exported in sectors: written beside them, and named by the manifest
mkdir -p shore/levels
cat > shore/project.json <<'JSON'
{"format": "lvl-project", "version": 100, "name": "shore", "tilesets": ["tilesets/t.tileset.json"],
 "levels": [{"name": "small", "file": "levels/small.json"}]}
JSON
python3 - "${INPUT}" <<'PY'
import json, os, sys
level = json.load(open(sys.argv[1]))
os.makedirs("shore/tilesets", exist_ok=True)
tileset = {"format": "lvl-tileset", "version": 100, "tileset": level["tilesets"][0]}
json.dump(tileset, open("shore/tilesets/t.tileset.json", "w"))
# What the editor writes for a member: the shared sections are the project's
for key in ("semantics", "materials", "seasons", "tilesets", "wfc", "auto_tiles", "steps"):
    level.pop(key, None)
json.dump(level, open("shore/levels/small.json", "w"))
PY
"${CONVERT}" shore --sectors=2 --memory=128
[[ -s shore/sectors/small/index.json && -s shore/sectors/small/0_0.json ]] || { echo "FAIL: no sectors"; exit 1; }
grep -q '"sectors": "sectors/small/index.json"' shore/project.json || { echo "FAIL: manifest"; exit 1; }
grep -q '"sector_size": 2' shore/project.json || { echo "FAIL: manifest has no sector size"; exit 1; }
# Their cells in binary files and back: the same files, byte for byte, and nothing left over
"${CONVERT}" shore --cells=inline --memory=128
if find shore -name '*.grid' | grep -q .; then echo "FAIL: cells left behind"; exit 1; fi
cp -r shore inline
"${CONVERT}" shore --cells=linked --memory=128
ls shore/levels/small.*.grid shore/sectors/small/0_0.grid
grep -q '"blob"' shore/levels/small.json || { echo "FAIL: the level links to nothing"; exit 1; }
cp -r shore linked
"${CONVERT}" shore --cells=inline --memory=128
diff -r inline shore || { echo "FAIL: inline -> linked -> inline changed the project"; exit 1; }
"${CONVERT}" shore --cells=linked --memory=128
diff -r linked shore || { echo "FAIL: linked -> inline -> linked changed the project"; exit 1; }
"${CONVERT}" a.json d.json --cells=linked --memory=128
"${CONVERT}" d.json e.json --memory=128
cmp a.json e.json || { echo "FAIL: a level on its own did not come back from linked cells"; exit 1; }
if "${CONVERT}" shore --cells=elsewhere --memory=128 2>/dev/null; then echo "FAIL: unknown --cells accepted"; exit 1; fi
if "${CONVERT}" shore --sectors=0 --memory=128 2>/dev/null; then echo "FAIL: empty sectors accepted"; exit 1; fi
echo PASS
