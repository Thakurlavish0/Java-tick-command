#!/usr/bin/env python3
"""Run every automated test in the repository.

``python3 scripts/run_tests.py`` discards Ctrl+C noise and returns a non-zero
exit code when anything fails, which is what the GitHub Actions workflow uses.
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def main() -> int:
    sys.path.insert(0, str(ROOT / "tests"))
    loader = unittest.TestLoader()
    suite = unittest.TestSuite()
    for pattern in ("test_*.py",):
        for path in sorted((ROOT / "tests").glob(pattern)):
            module_name = path.stem
            suite.addTests(loader.loadTestsFromName(module_name))
    runner = unittest.TextTestRunner(verbosity=2)
    result = runner.run(suite)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    raise SystemExit(main())
