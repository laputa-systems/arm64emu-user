#!/usr/bin/env python3
import json
import os
import sys


def failed(needs):
    # Pass only on success or a deliberate filter skip. Anything else
    # (failure, cancelled, abandoned, unknown) fails the aggregator.
    return sorted(
        name
        for name, value in needs.items()
        if value.get("result") not in ("success", "skipped")
    )


def main():
    bad = failed(json.loads(os.environ.get("NEEDS", "{}")))
    print("failed:", bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
