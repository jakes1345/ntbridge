#!/usr/bin/env python3
"""Executable entry point for ntswitch."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ntswitch.cli import main

if __name__ == "__main__":
    raise SystemExit(main())
