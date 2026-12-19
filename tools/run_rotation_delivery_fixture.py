"""Compatibility entry point for the retired rotation-delivery fixture.

The old single-tick fixture is retained under tests/manual_placement/retired.
This command now builds and runs the current BdsRotationDeliveryFixture so an
old CI invocation cannot silently report the obsolete test as current coverage.
"""
from pathlib import Path
import argparse
import runpy
import sys

parser=argparse.ArgumentParser()
parser.add_argument('--out',type=Path,required=True)
parser.add_argument('--interactive-only',action='store_true')
args=parser.parse_args()
repo=Path(__file__).resolve().parents[1]
sys.argv=[str(repo/'tools/run_bds_rotation_delivery_fixture.py'),'--out',str(args.out)]
if args.interactive_only:
    sys.argv.append('--interactive-only')
runpy.run_path(str(repo/'tools/run_bds_rotation_delivery_fixture.py'),run_name='__main__')
