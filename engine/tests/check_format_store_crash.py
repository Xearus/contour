import argparse
from pathlib import Path
import signal
import subprocess
import sys


CASE = "Bambu 3MF store writes complete box geometry and placement"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    arguments = parser.parse_args()
    result = subprocess.run(
        [str(arguments.executable), CASE, "-r", "compact"],
        capture_output=True, text=True, timeout=60)
    if result.returncode != -signal.SIGSEGV:
        print(result.stdout + result.stderr, file=sys.stderr)
        print("Bambu 3MF store crash changed; re-triage.", file=sys.stderr)
        return 1
    print("Recorded exact Bambu 3MF store SIGSEGV; see " + CASE)
    return 0


if __name__ == "__main__":
    sys.exit(main())
