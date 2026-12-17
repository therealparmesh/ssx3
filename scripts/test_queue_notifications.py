#!/usr/bin/env python3
"""Control late notifications around a newer wait using the actual queue code."""

import argparse
import json
import subprocess
import tempfile
from pathlib import Path

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--cxx", default="c++")
p.add_argument("--queue-source", type=Path)
p.add_argument("--queue-header", type=Path)
p.add_argument("--expect-lost-wake", action="store_true")
args = p.parse_args()
root = Path(__file__).resolve().parent.parent
source = (args.queue_source or root / "runtime/src/gs/queue.cpp").read_text()
header = (args.queue_header or root / "runtime/src/gs/queue.hpp").read_text()
fixture = (root / "tests/queue_notifications.cpp").read_text()
prelude = fixture.split("// BEGIN PRELUDE\n")[1].split("// END PRELUDE")[0]
test = fixture.split("// BEGIN TEST\n")[1].split("// END TEST")[0]

with tempfile.TemporaryDirectory(prefix="ps2-queue-notify-") as temporary:
    directory = Path(temporary)
    (directory / "queue.hpp").write_text(header)
    for producer, early in [(False, False), (True, False), (False, True), (True, True)]:
        fault = "missing-progress-counter" if early else "notifier-clears-flag"
        variants = ["current"] if args.expect_lost_wake else ["current", fault]
        if early and not args.expect_lost_wake:
            variants.append("burst-wrap")
        for variant in variants:
            code = source
            start = code.index("void futex_wait(")
            end = code.index("\n#endif", start)
            code = (
                code[:start]
                + "void futex_wait(std::atomic<std::uint32_t> &word,std::uint32_t seen,int timeout) { ::testWait(word,seen,timeout); }\nvoid futex_wake(std::atomic<std::uint32_t> &) { ::testNotify(); }\n"
                + code[end:]
            )
            if not early:
                # Simulate a previous waiter still registered at publication.
                # Delay the notification until the next wait is registered.
                flag = "producer_waiting_" if producer else "consumer_waiting_"
                needle = "    maximum_ = maximum;"
                assert code.count(needle) == 1
                code = code.replace(needle, needle + f"\n    {flag}.store(0x80000000u);")
            if producer:
                needle = "freed_.fetch_add(1);"
                assert code.count(needle) == 1
                code = code.replace(
                    needle, needle + "\n    if(::popOrdinal.fetch_add(1)==0)::afterFirstPublication();", 1
                )
                needle = "void wait(std::atomic<std::uint32_t> &value, std::uint32_t seen) {"
                assert code.count(needle) == 1
                code = code.replace(needle, needle + "\n    ::beforeWait();", 1)
            else:
                needle = "posted_.fetch_add(1);"
                assert code.count(needle) == 2
                code = code.replace(needle, needle + "\n    if(arg0==1)::afterFirstPublication();", 1)
                needle = "        consumer_waiting_.store(0);\n        return;\n    }\n#ifdef __EMSCRIPTEN__"
                assert code.count(needle) == 1
                code = code.replace(needle, needle.replace("\n#ifdef", "\n    ::beforeWait();\n#ifdef"), 1)
            if variant == "notifier-clears-flag":
                code = code.replace(
                    "if (consumer_waiting_.load() == wait_token(previous))",
                    "if (consumer_waiting_.exchange(0))",
                )
                code = code.replace(
                    "if (producer_waiting_.load() == wait_token(previous))",
                    "if (producer_waiting_.exchange(0))",
                )
            elif variant == "missing-progress-counter":
                counter = "freed_" if producer else "posted_"
                needle = counter + ".fetch_add(1);"
                assert needle in code
                code = code.replace(needle, counter + ".load();", 1)
            if variant == "burst-wrap":
                # Hold the waiter between arming and blocking across a burst
                # that wraps its progress counter through zero.
                needle = "    maximum_ = maximum;"
                assert code.count(needle) == 1
                code = code.replace(
                    needle, needle + "\n    posted_.store(0xffffffffu); freed_.store(0xffffffffu);"
                )
            label = ("producer" if producer else "consumer") + ("-early-" if early else "-late-") + variant
            cpp = directory / (label + ".cpp")
            exe = directory / label
            cpp.write_text(prelude + code + test)
            subprocess.run(
                [
                    args.cxx,
                    "-std=c++20",
                    "-O2",
                    "-pthread",
                    "-DTEST_BURST=" + str(int(variant == "burst-wrap")),
                    "-DTEST_PRODUCER=" + str(int(producer)),
                    "-DTEST_EARLY=" + str(int(early)),
                    str(cpp),
                    "-o",
                    str(exe),
                ],
                check=True,
            )
            result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=5)
            record = json.loads(result.stdout)
            broken = (args.expect_lost_wake and not early) or variant == fault
            assert result.returncode == int(broken), (label, result.stderr, record)
            assert record["timedOut"] == broken and record["contentsCorrect"], (label, record)
            if variant == "burst-wrap":
                assert record["notifications"] == 1, (label, record)
            print(label + ": " + ("lost wake reproduced" if broken else "wait progressed"))
