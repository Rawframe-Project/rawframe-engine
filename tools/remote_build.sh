#!/usr/bin/env bash
# Builds targets of the current branch for Windows on GitHub, waits, and puts
# the programs into out/windows-remote of this worktree, laid out as a build
# tree. For a machine with the graphics card and without the room to build.
# The branch is to be pushed as it stands: what is not pushed is not built.
#
#   tools/remote_build.sh rawframe_host_arena rawframe_render_scene_gpu_tests
#   tools/remote_build.sh --vulkan rawframe_host_arena
#
# --vulkan builds programs that draw through Vulkan in place of Direct3D 12 and
# puts them into out/windows-remote-vulkan.
#
# Run the programs from the worktree's root: the tests read the engine's files
# from where they are run. out/windows-remote/built.txt names the commit,
# the driver and the compiler; compare times only with those of a build made the
# same way.
set -euo pipefail
cd "$(dirname "$0")/.."
vulkan=false
[ "${1:-}" != --vulkan ] || { vulkan=true; shift; }
[ $# -gt 0 ] || { sed -n '2,/^[^#]/s/^# \{0,1\}//p' "$0"; exit 2; }
workflow="${RAWFRAME_REMOTE_WORKFLOW:-windows-programs.yml}"
branch="$(git branch --show-current)"
head="$(git rev-parse HEAD)"
[ -n "$branch" ] || { echo "remote_build: check a branch out first" >&2; exit 2; }
[ "$(git ls-remote origin "refs/heads/$branch" | cut -f1)" = "$head" ] ||
    { echo "remote_build: push $branch first; GitHub builds what it has" >&2; exit 2; }
[ -z "$(git status --porcelain --untracked-files=no)" ] ||
    echo "remote_build: what is changed here and not committed is not built" >&2

id="${head:0:9}-$$-$(date +%s)"
gh workflow run "$workflow" --ref "$branch" -f targets="$*" -f vulkan="$vulkan" -f id="$id" >/dev/null
run=""
for _ in $(seq 30); do
    run="$(gh run list --workflow "$workflow" --branch "$branch" --limit 20 --json databaseId,displayTitle \
        --jq "map(select(.displayTitle | endswith(\"$id\")))[0].databaseId // empty" || true)"
    [ -n "$run" ] && break
    sleep 4
done
[ -n "$run" ] || { echo "remote_build: GitHub shows no run for $id" >&2; exit 1; }
echo "remote_build: $(gh run view "$run" --json url --jq .url)"
# The build itself ends within its job's limit; only a GitHub that does not
# answer for five minutes ends the wait.
unanswered=0
while :; do
    state="$(gh run view "$run" --json status,conclusion --jq '.status + " " + .conclusion' || true)"
    [[ "$state" == completed* ]] && break
    unanswered=$([ -n "$state" ] && echo 0 || echo $((unanswered + 1)))
    [ "$unanswered" -lt 20 ] ||
        { echo "remote_build: GitHub does not answer; the build goes on there, see the link above" >&2; exit 1; }
    sleep 15
done
if [ "$state" != "completed success" ]; then
    echo "remote_build: the build ended with ${state#completed }" >&2
    gh run view "$run" --log-failed | sed 's/^[^\t]*\t[^\t]*\t[^ ]* //' | grep -A6 -E "error|FAILED|not a target" | head -60 >&2 || true
    exit 1
fi

# Unpacked beside the old one, which is then moved aside whole: nothing of it is
# deleted before the new one stands in its place. What a running program still
# holds is deleted by the next build.
into="out/windows-remote"
[ "$vulkan" = false ] || into="$into-vulkan"
rm -rf "$into.new"
mkdir -p "$into.new"
gh run download "$run" --name programs --dir "$into.new"
grep -qx "commit $head" "$into.new/built.txt" ||
    { echo "remote_build: built from another commit than $head, since $branch moved" >&2; exit 1; }
old="$into.old-$$"
[ ! -e "$into" ] || mv "$into" "$old" ||
    { echo "remote_build: $into is in use; the new programs are in $into.new" >&2; exit 1; }
mv "$into.new" "$into"
rm -rf "$into".old-* 2>/dev/null || true
cat "$into/built.txt"
find "$into" -name '*.exe'
