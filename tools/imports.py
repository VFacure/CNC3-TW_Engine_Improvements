"""Lists the PE imports of the game executable."""
import _deps, pefile
pe = pefile.PE(str(_deps.EXE))
for e in pe.DIRECTORY_ENTRY_IMPORT:
    names = [ (i.name or b'#%d' % i.ordinal).decode() for i in e.imports ]
    print(e.dll.decode(), len(names), ' '.join(names) if len(names) < 40 else ' '.join(names[:40]) + ' ...')
