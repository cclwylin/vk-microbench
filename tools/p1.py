#!/usr/bin/env python3
"""List or execute fixed P1 workloads without querying GPU timestamps."""

from presets import main

if __name__ == "__main__":
    main("p1", 11, 29, __doc__)
