#!/usr/bin/env python3
"""List or execute fixed P2 workloads without querying GPU timestamps."""

from presets import main

if __name__ == "__main__":
    main("p2", 30, 40, __doc__)
