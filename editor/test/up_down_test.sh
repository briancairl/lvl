#!/usr/bin/env bash
# Up/down test: the editor starts, runs a scripted session (demo level, heightmap, water-shedding and
# WFC jobs, undo/redo, JSON + binary save, binary load, PNG + mini-preview + tileset/WFC/path
# exports, then a project written to disk, a second level, a switch, a compaction, a rescan and an
# asset copied in, a member reopened by its file, a tileset imported from outside the tree and a
# save-and-switch) through the same code paths as the UI, and exits cleanly with no errors logged.
# Then it starts the editor again, which has to come back with the UI layout the session left.
#
# The session's own assertions are in app.cpp's smoke(); this checks what it left on disk, which is
# the half that running `lvl --smoke` by hand does not.
set -euo pipefail
BINARY="$(realpath "$1")"
# A software GL stack races inside Mesa itself, which would fail the thread-sanitizer build; the
# file says which report and why it is not ours. Ignored by builds that are not sanitized.
export TSAN_OPTIONS="suppressions=$(realpath "$2")${TSAN_OPTIONS:+:${TSAN_OPTIONS}}"
MAKE_FONT="$(realpath "$3")"
cd "${TEST_TMPDIR:-$(mktemp -d)}"
# The session plays with a soundfont if there is one here
"${MAKE_FONT}" smoke_font.sf2
# The per-user settings (recent files, bookmarks, the UI layout) go in a folder of the test's own,
# so a run by hand neither reads the user's layout nor overwrites it
export XDG_CONFIG_HOME="${PWD}/config"
rm -rf "${XDG_CONFIG_HOME}"
# The session commits and pushes the project it built (to a bare repository beside it), so git needs
# an identity -- and none of this machine's own git configuration, which is not the test's to read
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME="lvl smoke" GIT_AUTHOR_EMAIL="smoke@example.com"
export GIT_COMMITTER_NAME="lvl smoke" GIT_COMMITTER_EMAIL="smoke@example.com"
RUN=("${BINARY}" --smoke --frames=2000 --hidden --memory=320 --screenshot=final.png)
if [[ -z "${DISPLAY:-}" ]]; then
  RUN=(xvfb-run -a -s "-screen 0 1600x900x24" "${RUN[@]}")
fi
LOG="$(mktemp)"
if ! "${RUN[@]}" >"${LOG}" 2>&1; then
  cat "${LOG}"
  echo "FAIL: editor exited with an error"
  exit 1
fi
grep -v "(Debug:" "${LOG}" || true
fail() { echo "FAIL: $1"; exit 1; }
grep -q "Smoke test complete" "${LOG}" || fail "smoke session did not complete"
grep -q "Exited cleanly" "${LOG}" || fail "no clean exit"
# The session ends through "Save and quit": the open level -- by then the member File > New made in
# the project, after "Save and switch" switched to demo -- is saved on the way out. Matched from "Smoke test complete" onwards
# rather than in the last few lines, because saving a level into the tree can CHANGE THE INDEX
# and the manifest is then written after it, taking its tilesets, rules and scatter profiles with
# it. That is the documented behaviour, so a fixed-size tail makes this fail whenever the final
# save happens to record something.
sed -n '/Smoke test complete/,$p' "${LOG}" | grep -q "Saved level 'smoke_project/levels/smoke_new.json'" ||
  fail "did not save before quitting"
if grep -q "(Error:" "${LOG}"; then fail "errors were logged"; fi
for f in lvl_demo_atlas.png smoke.json smoke.lvlb smoke.png smoke_preview.png smoke.tileset.json smoke.wfc.json \
         smoke.paths.lvlb smoke.style.json final.png; do
  [[ -s "${f}" ]] || fail "${f} was not written"
done
grep -q '"lvl-level"' smoke.json || fail "smoke.json is not a level"
# And the project the session built: its manifest, the parts the manifest names, both member levels,
# the atlas copied in from outside the tree, and a layer written to artifacts/
for f in smoke_project/project.json smoke_project/levels/demo.json smoke_project/levels/east.json \
         smoke_project/assets/atlases/lvl_demo_atlas.png smoke_project/artifacts/demo.layer.png; do
  [[ -s "${f}" ]] || fail "${f} was not written"
done
grep -q '"lvl-project"' smoke_project/project.json || fail "the manifest is not a project"
ls smoke_project/tilesets/*.tileset.json >/dev/null 2>&1 || fail "the project wrote no tileset file"
ls smoke_project/rules/*.rules.json >/dev/null 2>&1 || fail "the project wrote no rule-set file"
# An object is the project's rather than the level's, and one was edited just before "Save and quit"
grep -q '"labelled on the way out"' smoke_project/objects/objects.json ||
  fail "quitting through Save left the project's unsaved changes behind"
# And one song, changed just before: it has a file of its own
grep -q '"bpm": 87' smoke_project/songs/new-song.song.json || fail "quitting through Save left the song's changes behind"
grep -q '"signal":"danger"' smoke_project/songs/new-song.song.json || fail "the song's file does not say what it follows"
grep -q '"type": *"vibrato"' smoke_project/songs/new-song.song.json || fail "the song's file has no vibrato in it"
grep -q '"waves"' smoke_project/songs/new-song.song.json || fail "the song's file has no wave in it"
grep -q '"curves"' smoke_project/songs/new-song.song.json || fail "the song's file has no curve in it"
grep -q '"second"' smoke_project/songs/new-song.song.json || fail "the song's file has no second shape of a curve in it"
# So has the dialogue, and the character says which one it is
DIALOGUE=smoke_project/dialogues/smoke-talk.dialogue.json
grep -q "Changed on the way out" "${DIALOGUE}" || fail "quitting through Save left the dialogue's changes behind"
grep -q '"dialogue": *"dialogues/smoke-talk.dialogue.json"' smoke_project/objects/objects.json ||
  fail "the character does not name their dialogue"
# And so have the behavior, and the one who has it
BEHAVIOR=smoke_project/behaviors/smoke-guard.behavior.json
grep -q '"seconds": *7' "${BEHAVIOR}" || fail "quitting through Save left the behavior's changes behind"
grep -q '"behavior": *"behaviors/smoke-guard.behavior.json"' smoke_project/objects/objects.json ||
  fail "the character does not name their behavior"
# A member level is saved in project scope, so its file carries none of the shared sections
if grep -q '^  "tilesets"' smoke_project/levels/demo.json; then
  fail "a member level was saved standalone, not in project scope"
fi
# The UI layout is kept in the user's config, not in the working directory, and says which windows
# were open as the session left them (the layout steps close the mini-preview and open Weather, and
# nothing after them changes either)
LAYOUT="${XDG_CONFIG_HOME}/lvl/layout.ini"
[[ -s "${LAYOUT}" ]] || fail "the UI layout was not written to the user's config"
[[ ! -e imgui.ini ]] || fail "ImGui wrote its own imgui.ini into the working directory"
windows() { sed -n '/^\[lvl\]\[Windows\]$/,/^$/p' "$1"; }
windows "${LAYOUT}" | grep -qx "minimap=0" || fail "the UI layout does not record the mini-preview closed"
windows "${LAYOUT}" | grep -qx "weather=1" || fail "the UI layout does not record the Weather window open"
FIRST="$(windows "${LAYOUT}")"
# A second launch reads it back: had it built the defaults instead, the mini-preview would be open
# and Weather closed when it writes the layout again on the way out
AGAIN=("${BINARY}" --frames=20 --hidden --memory=320)
if [[ -z "${DISPLAY:-}" ]]; then
  AGAIN=(xvfb-run -a -s "-screen 0 1600x900x24" "${AGAIN[@]}")
fi
if ! "${AGAIN[@]}" >"${LOG}" 2>&1; then
  cat "${LOG}"
  fail "the editor did not start again over the layout the session left"
fi
grep -q "Restored the UI layout from '${LAYOUT}'" "${LOG}" || fail "the second launch did not read the UI layout"
if grep -q "(Error:" "${LOG}"; then cat "${LOG}"; fail "errors were logged starting over the saved layout"; fi
[[ "$(windows "${LAYOUT}")" == "${FIRST}" ]] || fail "the second launch did not keep the windows the first left open"
if [[ -n "${TEST_UNDECLARED_OUTPUTS_DIR:-}" ]]; then
  cp final.png smoke.png smoke_preview.png "${TEST_UNDECLARED_OUTPUTS_DIR}/"
fi
echo "PASS"
