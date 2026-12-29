#!/usr/bin/env python3
"""Fail when OpenGame GCD files are tracked by git (their license forbids redistribution).

  python -P scripts/check_opengame_gcd.py [repo_dir]
Exit code 0 clean, 1 tracked files found, 2 not a git repository.
"""
import subprocess
import sys

repo = sys.argv[1] if len(sys.argv) > 1 else "."
result = subprocess.run(["git", "-C", repo, "ls-files", "-z", "--", ":(icase,glob)**/opengame_gcd/**"],
                        capture_output=True)
if result.returncode != 0:
    sys.stderr.write(result.stderr.decode("utf-8", "replace"))
    sys.exit(2)
tracked = [p for p in result.stdout.decode("utf-8", "replace").split("\0") if p]
for path in tracked:
    print(f"tracked OpenGame GCD file (remove from git): {path}")
sys.exit(1 if tracked else 0)
