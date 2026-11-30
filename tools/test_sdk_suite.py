#!/usr/bin/env python3
"""Run SDK/delivery tests with machine-readable skip evidence and a strict SDK gate."""
import argparse
import json
import os
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--require-sdk', action='store_true')
    parser.add_argument('--report', type=Path, default=ROOT / 'build/regression/sdk-results.json')
    args = parser.parse_args()
    if args.require_sdk and not os.environ.get('IDF_PATH'):
        parser.error('--require-sdk needs IDF_PATH pointing to ESP-IDF 5.5.5')
    suite = unittest.defaultTestLoader.discover(str(ROOT / 'tools/tests'))
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    skipped = [{'test': test.id(), 'reason': reason} for test, reason in result.skipped]
    status = 'failed' if not result.wasSuccessful() else ('partial' if skipped else 'passed')
    report = {'status': status, 'tests_run': result.testsRun, 'failures': len(result.failures),
              'errors': len(result.errors), 'skipped': skipped, 'required_sdk': args.require_sdk}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    if skipped:
        print('PARTIAL: skipped checks are not verified; the SDK build stage must run them.')
    return 1 if not result.wasSuccessful() or (args.require_sdk and skipped) else 0


if __name__ == '__main__':
    raise SystemExit(main())
