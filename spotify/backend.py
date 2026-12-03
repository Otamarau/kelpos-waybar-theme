#!/usr/bin/python3
"""Spotify metadata with a popup-only system-output Cava stream."""
import hashlib
import json
import os
from pathlib import Path
import selectors
import signal
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

CACHE = Path(os.environ.get('XDG_CACHE_HOME', Path.home() / '.cache')) / 'waybar-spotify'
CACHE.mkdir(parents=True, exist_ok=True)
stop = threading.Event()
visualizing = threading.Event()
state = {'title': 'Spotify is not running', 'artist': 'Open Spotify to start listening',
         'playing': False, 'available': False, 'art': '', 'bars': [0] * 24}
lock = threading.Lock()


def player(*args):
    try:
        return subprocess.run(['playerctl', '--player=spotify', *args], capture_output=True,
                              text=True, timeout=2, check=True).stdout.strip()
    except (subprocess.SubprocessError, OSError):
        return ''


def artwork(url):
    if not url.startswith('https://'):
        return ''
    target = CACHE / (hashlib.sha256(url.encode()).hexdigest() + '.img')
    if target.exists():
        return str(target)
    try:
        with urllib.request.urlopen(url, timeout=4) as response:
            data = response.read(8 * 1024 * 1024 + 1)
        if len(data) > 8 * 1024 * 1024:
            return ''
        with tempfile.NamedTemporaryFile(dir=CACHE, delete=False) as temp:
            temp.write(data)
        os.replace(temp.name, target)
        # Bound the cache to the most recent 60 covers.
        for old in sorted(CACHE.glob('*.img'), key=lambda p: p.stat().st_mtime, reverse=True)[60:]:
            old.unlink(missing_ok=True)
        return str(target)
    except (OSError, ValueError):
        return ''


def metadata():
    previous_url, cover = None, ''
    while not stop.is_set():
        status = player('status')
        # Individual values avoid parsing delimiter characters inside song titles.
        title = player('metadata', 'xesam:title') if status else ''
        artist = player('metadata', 'xesam:artist') if status else ''
        url = player('metadata', 'mpris:artUrl') if status else ''
        if url != previous_url or (url and not cover):
            cover = artwork(url)
            previous_url = url
        with lock:
            state.update(title=title or ('Nothing playing' if status else 'Spotify is not running'),
                         artist=artist or ('Choose a song in Spotify' if status else 'Open Spotify to start listening'),
                         available=bool(status), playing=status == 'Playing', art=cover)
        stop.wait(1)


def commands():
    for line in sys.stdin:
        if line.strip() == 'show':
            visualizing.set()
        elif line.strip() == 'hide':
            visualizing.clear()
    stop.set()


def stop_cava(cava):
    if cava is not None:
        cava.terminate()
        try:
            cava.wait(timeout=2)
        except subprocess.TimeoutExpired:
            cava.kill()
            cava.wait()
        cava.stdout.close()


def main():
    signal.signal(signal.SIGTERM, lambda *_: stop.set())
    signal.signal(signal.SIGINT, lambda *_: stop.set())
    threading.Thread(target=metadata, daemon=True).start()
    threading.Thread(target=commands, daemon=True).start()
    cava = None
    selector = selectors.DefaultSelector()
    with tempfile.TemporaryDirectory(prefix='waybar-spotify-') as temp:
        config = Path(temp) / 'cava.conf'
        config.write_text('[general]\nframerate = 24\nbars = 24\n[input]\nmethod = pulse\nsource = auto\n[output]\nmethod = raw\nraw_target = /dev/stdout\ndata_format = ascii\nascii_max_range = 100\n')
        pending = b''
        try:
            while not stop.is_set():
                if visualizing.is_set() and cava is None:
                    try:
                        cava = subprocess.Popen(['cava', '-p', str(config)], stdout=subprocess.PIPE,
                                                stderr=subprocess.DEVNULL)
                        os.set_blocking(cava.stdout.fileno(), False)
                        selector.register(cava.stdout, selectors.EVENT_READ)
                    except OSError:
                        pass
                elif not visualizing.is_set() and cava is not None:
                    if cava.stdout in [key.fileobj for key in selector.get_map().values()]:
                        selector.unregister(cava.stdout)
                    stop_cava(cava)
                    cava = None
                    pending = b''
                    with lock:
                        state['bars'] = [0] * 24
                for key, _ in selector.select(1 / 24 if visualizing.is_set() else 0.5):
                    chunk = os.read(key.fd, 8192)
                    if not chunk:
                        selector.unregister(key.fileobj)
                        with lock:
                            state['bars'] = [0] * 24
                        continue
                    pending += chunk
                    lines = pending.split(b'\n')
                    pending = lines.pop()
                    if lines:
                        try:
                            bars = [min(100, max(0, int(n))) for n in lines[-1].split(b';') if n][:24]
                            with lock:
                                state['bars'] = bars + [0] * (24 - len(bars))
                        except ValueError:
                            pass
                with lock:
                    print(json.dumps(state), flush=True)
        except BrokenPipeError:
            pass
        finally:
            stop.set()
            selector.close()
            stop_cava(cava)



if __name__ == '__main__':
    main()
