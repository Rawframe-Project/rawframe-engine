#!/usr/bin/env bash
# The checks, in five tiers. Each tier includes the one before it.
#
#   tools/check.sh quick     what builds nothing: the repository rules, the
#                            documentation check, the formatting of the
#                            files changed against origin/main, and, where a
#                            shader container changed, the WGSL of all of them
#                            in a browser. The pre-push hook runs it; CI is
#                            the full check.
#   tools/check.sh changed   also clang-development built, and the tests the
#                            change reaches but the integration ones.
#   tools/check.sh pr        what the pull request check runs, with the
#                            integration tests that CI leaves to main unless
#                            hosts/ or launcher/ changed: every rule on
#                            every file, clang-development and clang-sanitize
#                            built, the reached tests in both trees,
#                            gcc-debug and wasm-development built, every
#                            shader's WGSL in a browser, and the integration
#                            tests the change reaches in clang-development, a
#                            few at a time.
#   tools/check.sh full      what main runs after a merge: every test in
#                            clang-sanitize, gcc-debug and clang-thread, the
#                            web build and its tests, the web page against the
#                            dedicated server, real browsers playing the sample
#                            games, and every integration test.
#   tools/check.sh nightly   also clang-shipping and wasm-shipping, the
#                            tick and web download budgets measured in them,
#                            the games that draw under ThreadSanitizer,
#                            the elementary functions' errors against long
#                            double, and the tests labeled quarantined, whose
#                            failures it names and does not count.
#
#   tools/check.sh <pr|full|nightly> <part>
#                            one part of a tier, as CI runs them, each on a
#                            machine of its own: rules, a preset (its tree
#                            built and the tier's tests of it, the browsers
#                            with wasm-development), integration, and in
#                            nightly drawn-thread, tick-budget and web-budget.
#
# SHARD=1/2 runs the first of every two of a part's tests, 2/2 the others: two
# machines each build the tree and share its tests.
#
# The builds are the presets of CMakePresets.json, in out/<preset>, reused
# from run to run. Each tree's logs sit beside it. JOBS (default 8) bounds
# the jobs of the whole check, split between the trees that build at once.
set -euo pipefail

tier=${1:-changed}
case "$tier" in
quick | changed | pr | full | nightly) ;;
*)
    echo "usage: tools/check.sh [quick|changed|pr|full|nightly] [part]" >&2
    exit 2
    ;;
esac
part=${2:-}
# Of a branch that is pushed to have its shaders cooked (tools/hooks/pre-push).
uncooked=
if [ "$tier $part" = "quick uncooked" ]; then
    uncooked=1 part=
fi
case "$tier $part" in
*' ' | pr' 'rules | full' 'rules | nightly' 'rules) ;;
pr' 'clang-development | pr' 'clang-sanitize | pr' 'gcc-debug | pr' 'wasm-development | pr' 'integration) ;;
full' 'clang-development | full' 'clang-sanitize | full' 'clang-thread | full' 'gcc-debug) ;;
full' 'wasm-development | full' 'integration) ;;
nightly' 'clang-development | nightly' 'clang-sanitize | nightly' 'clang-thread | nightly' 'gcc-debug) ;;
nightly' 'wasm-development | nightly' 'integration | nightly' 'drawn-thread | nightly' 'tick-budget | nightly' 'web-budget) ;;
*)
    echo "check.sh: the $tier tier has no part \"$part\"" >&2
    exit 2
    ;;
esac

shard=${SHARD:-1/1}
if ! [[ "$shard" =~ ^([1-9])/([1-9])$ ]] || [ "${shard%/*}" -gt "${shard#*/}" ] || { [ -z "$part" ] && [ "$shard" != 1/1 ]; }; then
    echo "check.sh: SHARD is one of a part's shards, as 1/2" >&2
    exit 2
fi

cd "$(dirname "$0")/.."
root=$PWD
mkdir -p out
org=${ORG_DEFAULTS:-$root/../../.github}
jobs=${JOBS:-8}
start=$(date +%s)
failures=0

# Tests that drive windows, browsers, headsets or played games: a few
# end-to-end scenarios that may read the clock, kept out of the changed tier
# and run a few at a time, since each plays a server, a client and a GPU on
# the processor.
integration='^integration$'

step() { printf '\n== %s (%ss so far)\n' "$*" "$(($(date +%s) - start))"; }
fail() {
    printf 'FAILED: %s\n' "$*"
    failures=$((failures + 1))
}

# Where Mesa's software Vulkan (lavapipe) is installed, a device test that
# finds no adapter fails instead of skipping: pixels are checked, not
# assumed. The loader sees lavapipe alone, so every run draws on the same
# rasterizer and no hardware driver is probed from a sanitized test.
lavapipe=$(compgen -G "/usr/share/vulkan/icd.d/lvp_icd*.json" | head -1 || true)
if [ -n "$lavapipe" ]; then
    export RAWFRAME_REQUIRE_GPU=1 VK_DRIVER_FILES="$lavapipe"
fi
# Where the shader toolchain is installed (the pinned Slang compiler, and the
# tools of the Vulkan SDK release Maul RHI pins, which gen_shaders.py
# --fetch-sdk fetches into ~/.cache/rawframe), a material
# that needs its own program is cooked through it, and a test that finds no
# toolchain fails instead of skipping. On Linux the fetcher unpacks the tools
# into bin and lib; on macOS it runs the SDK's installer into sdk/macOS. Either
# way DXC finds its library beside it on its own. The toolchain is required
# only where every tool is its pin, since Maul RHI refuses to cook through
# any other and the tests would then fail for the machine's sake.
slangc="${RAWFRAME_SLANGC:-$HOME/.cache/rawframe/slang-2026.19/bin/slangc}"
sdk_release=$(sed -n 's/^SDK = "\(.*\)"$/\1/p' third_party/maul-rhi/tools/shader_tools.py)
sdk="$HOME/.cache/rawframe/vulkan-sdk-$sdk_release"
if [ "$(uname -s)" = Darwin ]; then
    sdk="$sdk/sdk/macOS"
fi
if [ -x "$slangc" ] && [ -x "$sdk/bin/dxc" ] && [ -x "$sdk/bin/spirv-cross" ]; then
    export RAWFRAME_SLANGC="$slangc" PATH="$sdk/bin:$PATH"
    if said=$(python3 -B tools/gen_shaders.py --tools 2>&1); then
        export RAWFRAME_REQUIRE_SHADER_TOOLCHAIN=1
    else
        printf 'check.sh: not every shader tool is its pin, and a cook takes no other:\n%s\n' "$said" >&2
    fi
fi

rules() {
    step "repository rules"
    python3 tools/check_repo.py || fail "repository rules"
    python3 tools/check_repo_test.py -q || fail "repository rules' tests"
    python3 tools/click_test.py -q || fail "click.py's tests"
    python3 tools/reap_test.py -q || fail "reap.py's tests"
    python3 tools/quarantined_test.py -q || fail "quarantined.py's tests"
    python3 tools/affected_test.py -q || fail "affected.py's tests"
    python3 tools/advisories_test.py -q || fail "advisories.py's tests"
    python3 tools/build_paths_test.py -q || fail "build_paths.py's tests"
    # The tool's tests change a copy of this tree, whose stamps are to be right.
    if [ -n "$uncooked" ]; then
        echo "skipped the shader containers' stamps and gen_shaders.py's tests: the branch is pushed to be cooked"
    else
        python3 tools/gen_shaders.py --check || fail "the shader containers' stamps"
        python3 tools/gen_shaders_test.py -q || fail "gen_shaders.py's tests"
    fi
    python3 tools/make_functions_test.py -q || fail "make_functions.py's tests"
    python3 tools/gen_math_constants.py --check || fail "the math constants"
    if [ -f "$org/scripts/docs_check.py" ]; then
        local exclude=()
        while read -r path; do
            [ -n "$path" ] && exclude+=(--exclude "$path")
        done < <(grep -v '^#' tools/docs-check-exclude.txt)
        python3 "$org/scripts/docs_check.py" "${exclude[@]}" || fail "documentation check"
    else
        echo "skipped the organization's documentation check: no checkout at $org"
    fi
}

format() {
    step "format"
    local sources
    if [ "$tier" = quick ] || [ "$tier" = changed ]; then
        local base
        base=$(git merge-base HEAD origin/main 2>/dev/null || echo HEAD)
        mapfile -t sources < <({
            git diff --name-only --diff-filter=d "$base" -- '*.h' '*.cpp'
            git ls-files --others --exclude-standard '*.h' '*.cpp'
        } | grep -v '^third_party/' | sort -u || true)
        if [ "${#sources[@]}" -eq 0 ]; then
            echo "no changed C++ file"
            return
        fi
    else
        mapfile -t sources < <(git ls-files --cached --others --exclude-standard '*.h' '*.cpp' |
            grep -v '^third_party/' || true)
        if [ "${#sources[@]}" -eq 0 ]; then
            fail "format: no C++ file found"
            return
        fi
    fi
    if ! clang-format-20 --dry-run --Werror "${sources[@]}" >out/format.log 2>&1; then
        head -20 out/format.log
        fail "format (run clang-format-20 -i on the files above)"
    fi
}

# Builds one preset and runs its tests. `select` is reached (the tests the
# change can reach), all, or none; `labels` is unit (every test but the
# integration ones), integration (those alone), drawn (those of them whose
# client draws, on a thread of its own beside the World), or every. Any
# targets named after the jobs are built in place of the whole tree.
build_and_test() {
    local preset=$1 select=$2 labels=$3 run_jobs=$4
    local targets=()
    [ "$#" -gt 4 ] && targets=(--target "${@:5}")
    step "$preset"
    if ! cmake --preset "$preset" >"out/$preset.configure.log" 2>&1; then
        # A tree whose cache no longer fits its preset (a compiler moved) is
        # made again from nothing, once.
        rm -rf "out/$preset"
        if ! cmake --preset "$preset" >"out/$preset.configure.log" 2>&1; then
            tail -20 "out/$preset.configure.log"
            fail "$preset configure"
            return
        fi
    fi
    # The sanitizers say nothing until a test runs, and clang-development
    # compiles the same files with the same compiler: where the change reaches
    # no test their tree is not built.
    local reached=""
    if [ "$select" = reached ]; then
        if ! reached=$(python3 tools/affected.py "out/$preset"); then
            fail "$preset: tools/affected.py could not tell the tests the change reaches"
            return
        fi
        if [ -z "$reached" ] && [ "$preset" = clang-sanitize ]; then
            printf '   %s: no test reached, nothing built\n' "$preset"
            return
        fi
    fi
    local began built
    began=$(date +%s)
    if ! cmake --build "out/$preset" -j "$run_jobs" "${targets[@]}" >"out/$preset.build.log" 2>&1; then
        grep -E 'error|FAILED' "out/$preset.build.log" | head -20
        fail "$preset build"
        return
    fi
    built=$(date +%s)
    [ "$select" = none ] && {
        printf '   %s: built in %ss\n' "$preset" "$((built - began))"
        return
    }
    # A test that fails now and then carries the label `quarantined`, with
    # its issue on the line above: until it is fixed it runs only in the
    # nightly tier, on its own (quarantined_tests), and is never retried.
    local filter=() excluded=(quarantined)
    [ "$labels" = unit ] && excluded+=(integration)
    [ "$labels" = integration ] && filter+=(-L "$integration")
    [ "$labels" = drawn ] && filter+=(-L "$integration" -R '^(client_.*|.*_drawn|plaza_split)$')
    filter+=(-LE "^($(IFS='|'; echo "${excluded[*]}"))\$")
    if [ "$select" = reached ]; then
        if [ -z "$reached" ]; then
            printf '   %s: built in %ss, no test reached\n' "$preset" "$((built - began))"
            return
        fi
        filter+=(-R "^(${reached//$'\n'/|})\$")
    fi
    # A shard takes every so many of the tests chosen, so what stands side by
    # side, as a module's fuzz targets do, is spread over them.
    if [ "${shard#*/}" -gt 1 ]; then
        local listed mine
        if ! listed=$(ctest --test-dir "out/$preset" -N "${filter[@]}"); then
            fail "$preset: ctest could not list the tests"
            return
        fi
        mine=$(sed -n 's/^ *Test *#[0-9]*: \([^ ]*\).*/\1/p' <<<"$listed" |
            awk -v at="${shard%/*}" -v of="${shard#*/}" 'NR % of == at % of')
        if [ -z "$mine" ]; then
            [ "$select" = reached ] || fail "$preset: no test in shard $shard"
            printf '   %s: built in %ss, no test in shard %s\n' "$preset" "$((built - began))" "$shard"
            return
        fi
        filter=(-R "^(${mine//$'\n'/|})\$")
    fi
    # Integration tests play a server, a client and a GPU each: a few at once.
    local test_jobs=$run_jobs
    [ "$labels" = integration ] && test_jobs=$((run_jobs < 4 ? run_jobs : 4))
    [ "$labels" = drawn ] && test_jobs=2
    # A test that sets no limit of its own ends after twenty minutes, so one
    # that hangs ends the check rather than holding it. A process a test
    # left running is killed and named, and fails the check (tools/reap.py).
    if python3 tools/reap.py ctest --test-dir "out/$preset" "${filter[@]}" --output-on-failure --timeout 1200 \
        -j "$test_jobs" >"out/$preset.$labels.log" 2>&1; then
        printf '   %s: built in %ss, %s tests in %ss: %s\n' "$preset" "$((built - began))" "$labels" \
            "$(($(date +%s) - built))" "$(grep -E '^[0-9]+% tests passed' "out/$preset.$labels.log" || echo none)"
        printf '   the longest: %s\n' "$(sed -nE 's/^ *[0-9]+\/[0-9]+ Test +#[0-9]+: ([^ ]+) .* ([0-9]+)\.[0-9]+ sec$/\2 s \1/p' \
            "out/$preset.$labels.log" | sort -rn | head -5 | paste -sd, | sed 's/,/, /g')"
        # A case that skips itself passes, so each reason is said: what a
        # machine lacks shows here, not as a check that ran.
        grep -hoE '^ *skip(ped)?: .*' "out/$preset/Testing/Temporary/LastTest.log" | sed 's/^ *//' | sort | uniq -c |
            sed 's/^ */   skipped inside a test: /' || true
    elif grep -q 'No tests were found' "out/$preset.$labels.log"; then
        printf '   %s: built in %ss, no %s test selected\n' "$preset" "$((built - began))" "$labels"
    else
        # Each failed test's last lines, cut short, after the first thing a
        # sanitizer said of it, whose stacks begin there, and the cases that
        # failed further up with what they expected; then what the reaper
        # killed while the tests ran, then the summary. The reaper's lines
        # fall among the tests' output, and a process left running fails
        # the tier with no test failed, so they are printed on their own.
        # CI's logs are public, and libFuzzer prints a finding's input from
        # its first mutation line on, so a fuzz target's output stops there:
        # the finding is reproduced by running the target locally.
        awk 'function flush() { if (shown) { print head; for (i = 1; i <= a && n - 40 >= from; i++) print said[i]
                                                       for (i = 1; i <= n - 40; i++) if (kept[i] ~ /^FAIL |: expected /) print kept[i]
                                                       for (i = (n > 40 ? n - 39 : 1); i <= n; i++) print kept[i] } }
             /^reap: / { next }
             /Test +#[0-9]+: / { flush(); shown = /\*\*\*|Failed|Exception|Timeout/; head = $0; n = a = 0
                                 fuzz = /_fuzz_/; dump = 0; next }
             /^(The following tests|[0-9]+% tests passed)/ { flush(); shown = 0 }
             fuzz && /^MS: [0-9]/ { dump = 1 }
             shown && !dump && a == 0 && /ThreadSanitizer: |AddressSanitizer: |LeakSanitizer: |: runtime error: / { from = n; a = 1; said[1] = substr($0, 1, 1200); kept[++n] = said[1]; next }
             shown && !dump { kept[++n] = substr($0, 1, 1200); if (a > 0 && a < 45) said[++a] = kept[n] }
             END { flush() }' "out/$preset.$labels.log"
        sed -n '/^[0-9]*% tests passed/q; /reap: /p' "out/$preset.$labels.log"
        sed -n '/^[0-9]*% tests passed/,$p' "out/$preset.$labels.log"
        fail "$preset $labels tests"
    fi
    # The quarantined of the drawn run with the integration ones.
    [ "$tier" = nightly ] && [ "$labels" != drawn ] && [ "${shard%/*}" = 1 ] && quarantined_tests "$preset" "$labels" "$test_jobs"
    return 0
}

# Runs a tree's quarantined tests of `labels`, as build_and_test names them.
# tools/quarantined.py says which failed, and does not count those.
quarantined_tests() {
    local preset=$1 labels=$2 run_jobs=$3
    local filter=()
    [ "$labels" = unit ] && filter+=(-LE '^integration$')
    [ "$labels" = integration ] && filter+=(-L "$integration")
    python3 tools/reap.py python3 tools/quarantined.py "out/$preset" "${filter[@]}" -j "$run_jobs" ||
        fail "$preset quarantined $labels tests"
}

# Runs build_and_test for each "preset select labels [weight]" spec at
# once, the jobs shared between them as their weights (1 where none is
# given), and prints each tree's report in order. A tree's weight is its
# share of the step's work, so the trees finish together: one that only
# builds would otherwise hold jobs idle while the slowest still has work.
# What does not divide goes to the first specs, one job each, so the
# slowest trees are named first; each tree has at least one job.
in_parallel() {
    local total=0 given=0 spec words share
    local shares=() pids=() names=()
    for spec in "$@"; do
        read -r -a words <<<"$spec"
        total=$((total + ${words[3]:-1}))
    done
    for spec in "$@"; do
        read -r -a words <<<"$spec"
        share=$((jobs * ${words[3]:-1} / total))
        shares+=("$share")
        given=$((given + share))
    done
    local i extra=$((jobs - given))
    for i in "${!shares[@]}"; do
        if [ "$extra" -gt 0 ]; then
            shares[i]=$((shares[i] + 1))
            extra=$((extra - 1))
        fi
        [ "${shares[i]}" -ge 1 ] || shares[i]=1
    done
    i=0
    for spec in "$@"; do
        read -r -a words <<<"$spec"
        local name="${words[0]}.${words[1]}.${words[2]}"
        (build_and_test "${words[0]}" "${words[1]}" "${words[2]}" "${shares[i]}") >"out/$name.check.log" 2>&1 &
        pids+=($!)
        names+=("$name")
        i=$((i + 1))
    done
    for i in "${!pids[@]}"; do
        wait "${pids[$i]}" || true
        cat "out/${names[$i]}.check.log"
        if grep -q '^FAILED' "out/${names[$i]}.check.log"; then
            failures=$((failures + 1))
        fi
    done
}

# The web page against the native dedicated server over WebTransport.
web_page() {
    step "web page"
    if tools/node_page.sh hosts/web_client/tests/browser_page.mjs \
        out/clang-development/hosts/dedicated_server/rawframe-server \
        out/wasm-development/hosts/web_client/rawframe-web-client.wasm "$root" >out/web-page.log 2>&1; then
        grep '^page:' out/web-page.log
    else
        tail -30 out/web-page.log
        fail "web page"
    fi
}

# Every engine shader's WGSL compiled by the browser's WebGPU, which takes a
# few seconds and nothing built. A shader that every device here draws with can
# still be one that no browser compiles. Skipped without Node, Puppeteer or its
# browser, unless RAWFRAME_REQUIRE_BROWSER says the machine has them.
web_shaders() {
    step "web shaders"
    local status=0
    mkdir -p out
    if ! command -v node >/dev/null; then
        echo "no Node" >out/web-shaders.log
        status=77
    else
        RAWFRAME_NODE_MODULES="${RAWFRAME_NODE_MODULES:-/opt/webtest/node_modules}" \
            PUPPETEER_CACHE_DIR="${PUPPETEER_CACHE_DIR:-/opt/webtest/cache}" \
            tools/node_page.sh tools/check_wgsl.mjs "$root" >out/web-shaders.log 2>&1 || status=$?
    fi
    if [ "$status" -eq 77 ] && [ -z "${RAWFRAME_REQUIRE_BROWSER:-}" ]; then
        echo "web shaders skipped: $(tail -1 out/web-shaders.log)"
    elif [ "$status" -ne 0 ]; then
        tail -30 out/web-shaders.log
        fail "web shaders"
    else
        grep '^page: [0-9]' out/web-shaders.log
    fi
}

# The same where the change has a container of them.
web_shaders_changed() {
    local base
    base=$(git merge-base HEAD origin/main 2>/dev/null || echo HEAD)
    if [ -n "$(git diff --name-only "$base" -- '*.mrsc' tools/check_wgsl.mjs)" ] ||
        [ -n "$(git ls-files --others --exclude-standard '*.mrsc')" ]; then
        web_shaders
    fi
}

# A real browser plays a 2D game and a 3D one from a canvas against a
# dedicated server, after the trees, never beside them: a page drawing a few
# frames a second misses its own expectations.
web_plays() {
    local game status
    for game in runners plaza; do
        step "web play $game"
        status=0
        RAWFRAME_NODE_MODULES="${RAWFRAME_NODE_MODULES:-/opt/webtest/node_modules}" \
            PUPPETEER_CACHE_DIR="${PUPPETEER_CACHE_DIR:-/opt/webtest/cache}" \
            tools/node_page.sh hosts/web_client/tests/browser_play.mjs \
            out/clang-development/hosts/export/rawframe-export \
            out/clang-development/hosts/cook/rawframe-cook out/clang-development/hosts/build/rawframe-build \
            out/clang-development/hosts/dedicated_server/rawframe-server \
            out/clang-development/hosts/bots/rawframe-bots \
            out/wasm-development/hosts/web_client/rawframe-web-client.wasm \
            out/wasm-development/third_party/maul-window/maul-window.mjs \
            out/wasm-development/third_party/maul-rhi/maul-rhi.mjs \
            out/wasm-development/third_party/maul-ui/maul-ui.mjs "$root" \
            "$game" >"out/web-play-$game.log" 2>&1 || status=$?
        if [ "$status" -eq 77 ]; then
            echo "web play skipped: no Puppeteer or no browser for it"
        elif [ "$status" -ne 0 ]; then
            grep '^page:' "out/web-play-$game.log" || true
            tail -30 "out/web-play-$game.log"
            fail "web play $game"
        else
            grep '^page:' "out/web-play-$game.log"
        fi
    done
}

tick_budget() {
    build_and_test clang-shipping none every "$jobs"
    [ "$failures" -eq 0 ] || return 0
    step "tick budget"
    tools/bench.sh check || fail "tick budget"
}

web_budget() {
    build_and_test wasm-shipping none every "$jobs"
    [ "$failures" -eq 0 ] || return 0
    step "web budget"
    tools/web_budget.sh check || fail "web budget"
}

elementary_error() {
    step "elementary error"
    out/clang-development/modules/base/rawframe_elementary_ulps || fail "elementary error"
}

# One part of a tier alone, for a machine that runs no other.
run_part() {
    local select=all
    [ "$tier" = pr ] && select=reached
    case "$part" in
    rules)
        rules
        format
        ;;
    integration) build_and_test clang-development "$select" integration "$jobs" ;;
    gcc-debug)
        [ "$tier" = pr ] && select=none
        build_and_test gcc-debug "$select" unit "$jobs"
        ;;
    wasm-development)
        [ "$tier" = pr ] && select=none
        build_and_test wasm-development "$select" every "$jobs"
        [ "$tier" != pr ] || web_shaders
        if [ "$tier" != pr ] && [ "$failures" -eq 0 ]; then
            # The native programs the pages play against.
            build_and_test clang-development none every "$jobs" rawframe-server rawframe-export rawframe-cook \
                rawframe-build rawframe-bots
            [ "$failures" -eq 0 ] || return 0
            web_page
            web_shaders
            web_plays
        fi
        ;;
    drawn-thread) build_and_test clang-thread all drawn "$jobs" ;;
    tick-budget) tick_budget ;;
    web-budget) web_budget ;;
    *)
        build_and_test "$part" "$select" unit "$jobs"
        if [ "$tier $part" = "nightly clang-development" ] && [ "$failures" -eq 0 ]; then
            elementary_error
        fi
        ;;
    esac
}

run_tier() {
    rules
    format
    case "$tier" in
    quick) # The rules and the format alone, and a changed shader in a browser.
        web_shaders_changed
        ;;
    changed)
        web_shaders_changed
        build_and_test clang-development reached unit "$jobs"
        ;;
    pr)
        # The web closure and gcc's tree are built too, their tests left to
        # full: what the web build alone refuses (a header another library
        # brings in natively, a constant only the native trees use) and what
        # gcc alone warns of then never reach main. The weights are the
        # trees' measured work: the sanitize tree's build and tests the
        # longest, the web tree's build alone the shortest.
        in_parallel "clang-development reached unit 2" "clang-sanitize reached unit 3" "gcc-debug none unit 1" \
            "wasm-development none every 1"
        if [ "$failures" -eq 0 ]; then
            build_and_test clang-development reached integration "$jobs"
        fi
        web_shaders
        ;;
    full | nightly)
        # Slowest first, as in_parallel hands out the jobs.
        in_parallel "clang-thread all unit" "clang-sanitize all unit" "gcc-debug all unit" \
            "clang-development all unit" "wasm-development all every"
        if [ "$failures" -eq 0 ]; then
            web_page
            web_shaders
            web_plays
            build_and_test clang-development all integration "$jobs"
        fi
        if [ "$tier" = nightly ] && [ "$failures" -eq 0 ]; then
            build_and_test clang-thread all drawn "$jobs"
            tick_budget
            web_budget
            elementary_error
        fi
        ;;
    esac
}

if [ -n "$part" ]; then run_part; else run_tier; fi

elapsed=$(($(date +%s) - start))
if [ "$failures" -eq 0 ]; then
    printf '\ncheck %s passed in %ss\n' "$tier${part:+ $part}" "$elapsed"
else
    printf '\ncheck %s FAILED (%s) in %ss\n' "$tier${part:+ $part}" "$failures" "$elapsed"
    exit 1
fi
