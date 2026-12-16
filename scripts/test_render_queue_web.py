#!/usr/bin/env python3
"""Exercise the real producer-to-main Wasm queue wake without game assets."""

import argparse
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--emxx", default=str(root / "tools/emsdk/upstream/emscripten/em++"))
parser.add_argument("--queue-source", type=Path, default=root / "runtime/src/gs/queue.cpp")
parser.add_argument(
    "--expect-timeout",
    action="store_true",
    help="Verify the preceding queue implementation as a negative control",
)
args = parser.parse_args()
with tempfile.TemporaryDirectory(prefix="ps2-render-queue-") as directory:
    modes = (
        [("proxy", True, True)]
        if args.expect_timeout
        else [
            ("native", False, False),
            ("disabled", True, False),
            ("proxy", True, True),
        ]
    )
    for name, compiled_proxy, enabled_proxy in modes:
        target = Path(directory) / (name + ".cjs")
        command = [
            args.emxx,
            str(root / "tests/render_queue_web.cpp"),
            str(args.queue_source),
            "-I" + str(root / "runtime/src/gs"),
            "-std=c++20",
            "-O2",
            "-fexceptions",
            "-pthread",
            "-sASYNCIFY",
            "-sPTHREAD_POOL_SIZE=1",
            "-sDISABLE_EXCEPTION_CATCHING=0",
            "-sEXIT_RUNTIME=1",
            "-sENVIRONMENT=node",
            "-sEXPORTED_FUNCTIONS=_main,_emscripten_force_exit",
            # Select the browser-main wait branch on Node's main runtime thread;
            # SDK worker detection and proxy delivery remain real and unchanged.
            "-Demscripten_is_main_browser_thread=emscripten_is_main_runtime_thread",
            "-o",
            str(target),
        ]
        if compiled_proxy:
            command += ["-DPS2_RENDER_PROXY_WAKE"]
        if enabled_proxy:
            command += ["-DPS2_TEST_RENDER_PROXY_ENABLED"]
        subprocess.run(command, check=True)
        result = subprocess.run(["node", str(target)], capture_output=True, text=True, timeout=20)
        text = result.stdout + result.stderr
        if args.expect_timeout:
            assert result.returncode == 1 and "FAIL: native producer wake timed out" in text, text
            print("Baseline correctly times out with native-promise and RAF delivery withheld")
        else:
            marker = "PASS: explicit Wasm producer" if enabled_proxy else "PASS: native Wasm queue wait"
            assert result.returncode == 0 and marker in text and "FAIL:" not in text, text
            print(name + ": " + result.stdout.strip())

    if not args.expect_timeout:
        # Exercise the actual full-capacity wrap protocol with Node's real
        # shared Wasm memory/pthreads and the asynchronous main-thread wait.
        shim = Path(directory) / "refresh.js"
        shim.write_text(
            "globalThis.requestAnimationFrame = callback => setTimeout(() => callback(performance.now()), 1);\n"
            "globalThis.cancelAnimationFrame = clearTimeout;\n"
        )
        target = Path(directory) / "large.cjs"
        subprocess.run(
            [
                args.emxx,
                str(root / "tests/queue_large.cpp"),
                str(args.queue_source),
                "-I" + str(root / "runtime/src"),
                "-I" + str(root / "runtime/src/gs"),
                "-std=c++20",
                "-O2",
                "-fexceptions",
                "-pthread",
                "-DPS2_QUEUE_WEB_CASES",
                "-sASYNCIFY",
                "-sPTHREAD_POOL_SIZE=2",
                "-sDISABLE_EXCEPTION_CATCHING=0",
                "-sEXIT_RUNTIME=1",
                "-sENVIRONMENT=node",
                "-sALLOW_MEMORY_GROWTH=1",
                "--pre-js",
                str(shim),
                "-o",
                str(target),
            ],
            check=True,
        )
        result = subprocess.run(["node", str(target)], capture_output=True, text=True, timeout=30)
        text = result.stdout + result.stderr
        assert result.returncode == 0 and "full-capacity wrapping commands" in text and "FAIL:" not in text, (
            text
        )
        print("large: " + result.stdout.strip())
