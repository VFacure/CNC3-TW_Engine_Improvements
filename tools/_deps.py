"""Puts capstone and pefile on sys.path. They are vendored by the sibling Minimap_Rotator project;
set TWENG_PYDEPS to use another folder."""
import os, sys
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
DEPS = os.environ.get('TWENG_PYDEPS') or str(ROOT.parent / 'Minimap_Rotator' / 'tools' / 'python_deps')
if DEPS not in sys.path:
    sys.path.insert(0, DEPS)
EXE = Path(os.environ.get('TWENG_EXE') or ROOT / 'sandbox' / 'exe' / 'cnc3game.dat')
