"""Has OpenVI (https://github.com/PhialsBasement/OpenVI) make the tables of contents that LeonidaWalker reads.

usage: python make_tables.py OPENVI_FOLDER GAME_FOLDER [--workers N] [--only NAME]

OpenVI has to be set up first, as its README says: `pip install -r requirements.txt`, and RPF9_EXE, RPF9_KEYBANK and RPF9_CRYPT_CFG
pointing at what its tools recovered from your own copy of the game. All the work is done by OpenVI's own scripts; this one only
calls them for every archive. Archives that are done already are skipped, so it can be started again after an update of the game.
"""
import argparse
import os
import subprocess
import sys

TOP = '000000000000.toc.bin'


def current(folder, archive):
    """A table starts with the first 64 bytes of its archive."""
    try:
        with open(os.path.join(folder, TOP), 'rb') as table, open(archive, 'rb') as stream:
            head = stream.read(64)
            return len(head) == 64 and table.read(64) == head
    except OSError:
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('openvi')
    parser.add_argument('game')
    parser.add_argument('--workers', type=int, default=min(6, os.cpu_count() or 1), help='each takes some 200 MB of memory')
    parser.add_argument('--only', help='one archive, without .rpf')
    args = parser.parse_args()
    scripts = os.path.join(os.path.abspath(args.openvi), 'openvi')
    if not os.path.isfile(os.path.join(scripts, 'rpf9_nested.py')):
        sys.exit(f'{args.openvi} is not OpenVI (no openvi/rpf9_nested.py)')
    os.environ['RPF9_GAME'] = os.path.abspath(args.game)
    missing = [k for k in ('RPF9_EXE', 'RPF9_KEYBANK', 'RPF9_CRYPT_CFG') if not os.environ.get(k)]
    if missing:
        sys.exit('OpenVI is not set up yet: ' + ', '.join(missing) + ' not set (see "Settings" and "Recovering the keys" in its README)')
    # where LeonidaWalker looks, whatever RPF9_TOC_DIR says
    where = os.environ['RPF9_TOC_DIR'] = os.path.join(os.path.expanduser('~'), '.cache', 'openvi', 'toc')
    sys.path.insert(0, scripts)
    import rpf9_fs

    archives = {n: p for n, p in rpf9_fs.archive_paths().items() if not args.only or n == args.only}
    if not archives:
        sys.exit(f'no .rpf archives in {args.game}')
    failed = []
    for i, (name, path) in enumerate(sorted(archives.items()), 1):
        folder = os.path.join(where, name)
        if current(folder, path):
            print(f'[{i}/{len(archives)}] {name}: there already', flush=True)
            continue
        print(f'[{i}/{len(archives)}] {name}', flush=True)
        if os.path.isdir(folder):                       # of an older version of the game
            for old in os.listdir(folder):
                if old.endswith('.toc.bin'):
                    os.remove(os.path.join(folder, old))
        done = subprocess.run([sys.executable, 'rpf9_nested.py', path, folder, '--workers', str(args.workers)], cwd=scripts)
        if done.returncode:
            failed.append(name)
            continue
        rpf9_fs.Archive(name, path).table(0)            # the archive's own table, last: without it all of this is done again
    if failed:
        sys.exit('not made: ' + ', '.join(failed))
    print('All tables are there. Start LeonidaWalker.')


if __name__ == '__main__':
    main()
