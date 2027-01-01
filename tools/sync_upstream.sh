#!/bin/bash
# Merges the original project's new commits into this repo, keeping this repo's
# own changes (Settings > Walking, the finds on the walk, the installer workflow).
#
#   bash tools/sync_upstream.sh            # merge upstream/funpack into the current branch
#
# Exit codes: 0 merged (or already up to date: see the last line), 2 a conflict that
# needs a person (nothing is committed, the tree is left clean), 1 anything else.
#
# It NEVER takes upstream's side over ours to make a conflict go away. The only
# things it handles automatically are the ones that collide on EVERY release, and
# for each it re-applies this repo's change from data rather than guessing:
#   - i18n.h / i18n.cpp / cjkfont.h: upstream appends strings at the same row ends
#     ours do. Ours are taken out before merging and put back after with
#     tools/walk_strings.py, then the CJK glyphs are regenerated.
#   - FW_VERSION and the README badge: upstream's version is taken, plus "-walk".
#   - links to the installer and repo: put back to upstream's before merging and
#     pointed at this repo again after.
#   - .github/workflows/pages.yml: upstream's deploy, deleted here on purpose.
# Anything else that collides -- including upstream building something like
# Settings > Walking itself -- stops the merge for a person to decide.
set -e
cd "$(dirname "$0")/.."
UPSTREAM_URL="${UPSTREAM_URL:-https://github.com/botero50/TamaPoke}"
UPSTREAM_BRANCH="${UPSTREAM_BRANCH:-funpack}"
ME="lam411-hash/poke-1.75-v2"
SUFFIX="-walk"   # plus this repo's own release number (walk6...), kept from before the merge

git remote get-url upstream >/dev/null 2>&1 || git remote add upstream "$UPSTREAM_URL"
git fetch -q upstream "$UPSTREAM_BRANCH"
U="upstream/$UPSTREAM_BRANCH"

if git merge-base --is-ancestor "$U" HEAD; then
  echo "UP_TO_DATE: nothing new on $UPSTREAM_URL ($UPSTREAM_BRANCH)"
  exit 0
fi
BASE="$(git merge-base HEAD "$U")"
START="$(git rev-parse HEAD)"
MY_SUFFIX="$(sed -n 's/^#define FW_VERSION ".*\(-walk[0-9]*\)".*/\1/p' TamaPoke.ino | head -1)"
[ -n "$MY_SUFFIX" ] || MY_SUFFIX="$SUFFIX"
echo "upstream has $(git rev-list --count HEAD.."$U") new commit(s):"
git log --oneline HEAD.."$U" | head -20

fw_of() { sed -n 's/^#define FW_VERSION "\(.*\)".*/\1/p' "$1" | head -1; }
links_to_upstream() {
  sed -i "s#https://lam411-hash.github.io/poke-1.75-v2/web/#https://botero50.github.io/TamaPoke/web/#g; s#https://github.com/lam411-hash/poke-1.75-v2#https://github.com/botero50/TamaPoke#g" README.md web/index.html
}
links_to_me() {
  sed -i "s#https://botero50.github.io/TamaPoke/web/#https://lam411-hash.github.io/poke-1.75-v2/web/#g; s#https://github.com/botero50/TamaPoke/releases#https://github.com/$ME/releases#g" README.md
  sed -i "s#https://github.com/botero50/TamaPoke#https://github.com/$ME#g" web/index.html
}
badge_line() { grep -n 'img.shields.io/badge/firmware-' README.md | head -1 | cut -d: -f1; }

# 1. Step our always-colliding changes back to the merge base, in a commit of its own
for f in i18n.h i18n.cpp cjkfont.h; do git show "$BASE:$f" > "$f"; done
BASE_FW="$(git show "$BASE:TamaPoke.ino" | sed -n 's/^#define FW_VERSION "\(.*\)".*/\1/p' | head -1)"
sed -i "s/^#define FW_VERSION \".*\"/#define FW_VERSION \"$BASE_FW\"/" TamaPoke.ino
BL="$(badge_line)"; BASE_BADGE="$(git show "$BASE:README.md" | grep -m1 'img.shields.io/badge/firmware-')"
[ -n "$BL" ] && [ -n "$BASE_BADGE" ] && python3 - "$BL" "$BASE_BADGE" <<'PY'
import sys
n, line = int(sys.argv[1]), sys.argv[2]
L = open('README.md', encoding='utf-8').read().split('\n'); L[n-1] = line
open('README.md', 'w', encoding='utf-8').write('\n'.join(L))
PY
links_to_upstream
git add -A i18n.h i18n.cpp cjkfont.h TamaPoke.ino README.md web/index.html
git commit -q -m "sync: step this repo's strings, version and links back to upstream's before merging" || true

# 2. Merge
if ! git merge --no-ff --no-commit "$U" >/tmp/merge.log 2>&1; then
  git rm -q --ignore-unmatch .github/workflows/pages.yml 2>/dev/null || true   # deleted here on purpose
  LEFT="$(git diff --name-only --diff-filter=U)"
  if [ -n "$LEFT" ]; then
    echo "CONFLICT: upstream and this repo changed the same lines in:"
    echo "$LEFT" | sed 's/^/  /'
    git merge --abort
    git reset -q --hard "$START"
    exit 2
  fi
fi
git rm -q --ignore-unmatch .github/workflows/pages.yml 2>/dev/null || true

# 3. Put ours back on top of what upstream now has
python3 tools/walk_strings.py
python3 tools/gen_cjk.py >/dev/null
UP_FW="$(fw_of TamaPoke.ino)"
NEW_FW="${UP_FW%%-walk*}$MY_SUFFIX"
sed -i "s/^#define FW_VERSION \".*\"/#define FW_VERSION \"$NEW_FW\"/" TamaPoke.ino
BADGE_VER="v$(echo "$NEW_FW" | sed 's/-/--/g')"
sed -i -E "s#(img.shields.io/badge/firmware-)[^)]*-8A2BE2#\1${BADGE_VER}-8A2BE2#" README.md
links_to_me
git add -A
git commit -q -m "Merge upstream $UPSTREAM_BRANCH ($UP_FW) into this repo as $NEW_FW

Upstream's new commits merged; this repo's Settings > Walking strings re-added
(tools/walk_strings.py), CJK glyphs regenerated, links pointed back here."
echo "MERGED: upstream $UP_FW -> $NEW_FW"
