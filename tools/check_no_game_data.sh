#!/usr/bin/env bash
# Refuses to let game data, keys or recompiled code into a commit. Run before every push
# (or install as a hook: ln -s ../../tools/check_no_game_data.sh .git/hooks/pre-commit).
# Checks the staged files: no private/ or refs/ paths, no dump/key/shader/binary extensions, no binary blobs (the
# app's icon, an original drawing, its desktop forms and our compiled online flow are the only ones allowed), no pictures
# of the game, no generated recompiler output (function bodies named after guest addresses), no key material.
# With a commit range (tools/check_no_game_data.sh <base>...HEAD, as .github/workflows/game_data.yml runs it): the
# files that range adds or changes instead.
cd "$(git rev-parse --show-toplevel)" || exit 1
bad=0
while IFS= read -r f; do
  [ -f "$f" ] || continue
  case "$f" in
    private/*|refs/*) echo "BLOCKED (local-only folder): $f"; bad=1; continue ;;
  esac
  lf=$(printf '%s' "$f" | tr '[:upper:]' '[:lower:]')  # (macOS ships bash 3.2: no ${f,,})
  case "$lf" in
    assets/fonts/*.ttf) continue ;;  # the menus' fonts (Fredoka, Nunito: SIL OFL; Lucide's icons: ISC), docs/UI_DESIGN.md
  esac
  case "$lf" in
    *.nsp|*.xci|*.nca|*.nso|*.npdm|*.keys|*.tik|*.cert|*.spv|*.bin|*.bfsha|*.bntx|*.szs|*.zs|*.sarc|*.bfres|*.ttf|*.otf|\
    *.bfttf|*.bfotf|*.msbt|*.bcsv|*.byml|*.pack)  # the last: a translation's or a parameter mod's files
      echo "BLOCKED (game/derived file type): $f"; bad=1; continue ;;
  esac
  case "$lf" in
    android/res/mipmap-*/*.png) continue ;;  # the launcher icon (the emblem, tools/make_emblem.py)
    assets/acnhrecomp.png|assets/acnhrecomp.ico|assets/acnhrecomp.icns) continue ;;  # the same
    games/acnh/eventflow/ph_online.bfevfl) continue ;;  # our own flow, compiled from PH_Online.evfl beside it
  esac
  if [ "$(head -c 8000 "$f" | LC_ALL=C tr -d '\000' | wc -c)" -ne "$(head -c 8000 "$f" | wc -c)" ]; then
    echo "BLOCKED (binary content): $f"; bad=1; continue
  fi
  if grep -qE '^void (main|sdk|subsdk[0-9])_[0-9A-F]{8}\(nx::CPU' "$f"; then
    echo "BLOCKED (recompiled game code): $f"; bad=1; continue
  fi
  if grep -qiE '^(master_key|header_key|titlekek|key_area_key|aes_kek_generation)[_0-9a-z]* *= *[0-9a-f]{32}' "$f"; then
    echo "BLOCKED (key material): $f"; bad=1; continue
  fi
done < <(if [ $# -gt 0 ]; then git diff --name-only --diff-filter=ACMR "$1"; else git diff --cached --name-only --diff-filter=ACMR; fi)
[ $bad = 0 ] && echo "ok: no game data in the change" || { echo "change refused"; exit 1; }
