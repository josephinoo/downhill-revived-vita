"""One turn of the Vita3K loop: install a VPK, run it, wait for its log's ready line, take a picture,
close it (finding 299). Says nothing about speed: only a console's timing counts.

    python port/vita/run_vita3k.py build/vita/game/game.vpk --log dhd.log --ready "vita time" --out build/vita/run

macOS only (the window's picture is screencapture's). Closes only the emulator it started, and runs it
on files of its own (DHD_DEVCACHES/vita3k: the installed firmware cloned, the settings copied), so
the player's Vita3K library and settings are never touched.
Exit codes: 0 ready, 1 the program or the emulator ended or never got ready, 2 setup."""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import zipfile
from pathlib import Path

APP = Path(os.environ.get('VITA3K', '/Applications/Vita3K.app/Contents/MacOS/Vita3K'))
INSTALLED = Path(os.environ.get('VITA3K_HOME', Path.home() / 'Library/Application Support/Vita3K/Vita3K'))
OWN = Path(os.environ.get('DHD_DEVCACHES') or Path.home() / 'DevCaches') / 'vita3k'
HOME = OWN / 'Library/Application Support/Vita3K/Vita3K'   # CFFIXED_USER_HOME=OWN: -r only knows apps of the default place
FS = HOME / 'fs'
# the program's window by the emulator's process id: the biggest one that is not the app library
# (its title is "Vita3K v..."); every window's title goes to stderr
WINDOW = r'''import CoreGraphics
import Foundation
let pid = Int(CommandLine.arguments[1])!
let all = CGWindowListCopyWindowInfo([.optionAll], kCGNullWindowID) as! [[String: Any]]
var best = (0.0, 0)
for w in all where w["kCGWindowOwnerPID"] as? Int == pid {
    let name = w["kCGWindowName"] as? String ?? ""
    FileHandle.standardError.write(Data("window: \(name)\n".utf8))
    if name.hasPrefix("Vita3K v") { continue }
    let b = w["kCGWindowBounds"] as! [String: Double]
    let area = b["Width"]! * b["Height"]!
    if area > best.0 { best = (area, w["kCGWindowNumber"] as! Int) }
}
print(best.1)
'''


def set_up(own=()):
    if not FS.exists():
        partial = HOME / 'fs.partial'
        shutil.rmtree(partial, ignore_errors=True)
        partial.mkdir(parents=True)
        for part in (INSTALLED / 'fs').iterdir():
            if part.is_dir() and part.name != 'ux0':
                subprocess.run(['cp', '-Rc', part, partial / part.name], check=True)   # -c: APFS clones
        user = INSTALLED / 'fs/ux0/user'
        (partial / 'ux0').mkdir()
        if user.exists():
            subprocess.run(['cp', '-Rc', user, partial / 'ux0/user'], check=True)
        partial.rename(FS)
    settings = (INSTALLED / 'config.yml').read_text()
    for name, value in (('pref-path', FS), ('check-for-updates-mode', 0), ('discord-rich-presence', 'false'), *own):
        settings = re.sub(r'(?m)^%s:.*$' % name, lambda m: '%s: %s' % (name, value), settings)
    (HOME / 'config.yml').write_text(settings)


def install(vpk):
    """The package's files where the emulator keeps an installed app; its title id."""
    with zipfile.ZipFile(vpk) as z:
        sfo = z.read('sce_sys/param.sfo')
        keys, data, count = struct.unpack_from('<III', sfo, 8)
        title = None
        for i in range(count):
            key, _, size, _, at = struct.unpack_from('<HHIII', sfo, 20 + 16 * i)
            if sfo[keys + key:].split(b'\0', 1)[0] == b'TITLE_ID':
                title = sfo[data + at:data + at + size].rstrip(b'\0').decode()
        if not title or not re.fullmatch(r'[A-Z0-9]{9}', title):
            raise SystemExit('no title id in ' + str(vpk))
        app = FS / 'ux0/app' / title
        shutil.rmtree(app, ignore_errors=True)
        z.extractall(app)
    return title


def window_tool(out):
    source, tool = out / 'window.swift', out / 'window'
    if not tool.exists() or not source.exists() or source.read_text() != WINDOW:
        source.write_text(WINDOW)
        subprocess.run(['swiftc', '-O', source, '-o', tool], check=True, timeout=120)
    return tool


def picture(pid, out, tool):
    found = subprocess.run([tool, str(pid)], capture_output=True, text=True, timeout=10)
    print(found.stderr, end='')
    window = found.stdout.strip()
    if window in ('', '0'):
        return False
    return subprocess.run(['screencapture', '-x', '-o', '-l' + window, out], timeout=10).returncode == 0 and out.exists()


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    p.add_argument('vpk', type=Path)
    p.add_argument('--log', required=True, help="the program's log in ux0:data/downhill")
    p.add_argument('--ready', default='ready', help='text in that log that ends the wait')
    p.add_argument('--timeout', type=float, default=45)
    p.add_argument('--after', type=float, default=1, help='seconds from ready to the picture')
    p.add_argument('--data', type=Path, action='append', default=[], help='a file to copy into ux0:data/downhill (NAME=PATH renames)')
    p.add_argument('--env', action='append', default=[], help='DHD_NAME=value for the game (its ux0:data/downhill/vita.txt)')
    p.add_argument('--set', action='append', default=[], help="NAME=value of the emulator's config.yml for this run "
                   "(disable-surface-sync=false: the game's own pictures, DHD_VITA_LOOK, are black without it)")
    p.add_argument('--shots', type=int, default=1, help='pictures, spread over --after seconds (screen-N.png; the last is screen.png)')
    p.add_argument('--out', type=Path, default=Path('build/vita/run'))
    a = p.parse_args()
    if not APP.exists() or not a.vpk.exists():
        print('missing:', APP if not APP.exists() else a.vpk)
        return 2
    a.out.mkdir(parents=True, exist_ok=True)
    out = a.out.resolve()
    tool = window_tool(out)  # before the emulator: a failure here leaves nothing running
    set_up([item.split('=', 1) for item in a.set])
    title = install(a.vpk)
    log = FS / 'ux0/data/downhill' / a.log
    log.unlink(missing_ok=True)
    for item in a.data:
        name, _, path = str(item).rpartition('=')
        log.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, log.parent / (name or Path(path).name))
    log.parent.mkdir(parents=True, exist_ok=True)
    (log.parent / 'vita.txt').write_text(''.join(line + '\n' for line in a.env))
    for old in out.glob('screen*.png'):
        old.unlink()
    with open(out / 'vita3k.log', 'w') as f:
        game = subprocess.Popen([APP, '-r', title], env={**os.environ, 'CFFIXED_USER_HOME': str(OWN), 'HOME': str(OWN)}, stdout=f, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        try:
            end, ready = time.time() + a.timeout, False
            while time.time() < end and game.poll() is None and not ready:
                time.sleep(0.25)
                ready = log.exists() and a.ready in log.read_text(errors='replace')
            ended = game.poll()
            for n in range(1, a.shots + 1) if ready else ():
                time.sleep(a.after / a.shots)
                ended = game.poll()
                if ended is not None:
                    break
                if n < a.shots:
                    picture(game.pid, out / f'screen-{n}.png', tool)
            shot = ended is None and picture(game.pid, out / 'screen.png', tool)
        finally:
            if game.poll() is None:
                game.terminate()
                try:
                    game.wait(5)
                except subprocess.TimeoutExpired:
                    game.kill()
    text = log.read_text(errors='replace') if log.exists() else ''
    (out / a.log).write_text(text)
    print(text[-3000:], end='')
    print('ready' if ready else 'NOT READY', '| emulator', 'ran' if ended is None else 'ended by itself (%d)' % ended,
          '| picture', out / 'screen.png' if shot else 'none', '| emulator log', out / 'vita3k.log')
    return 0 if ready and ended is None else 1


if __name__ == '__main__':
    sys.exit(main())
