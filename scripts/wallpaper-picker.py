#!/usr/bin/python3
"""Thumbnail wallpaper picker for Hyprpaper 0.8+, with per-display persistence."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CONFIG = Path.home() / '.config/hypr/hyprpaper.conf'
CACHE = Path(os.environ.get('XDG_CACHE_HOME', Path.home() / '.cache')) / 'wallpaper-picker'
STATE = Path(os.environ.get('XDG_STATE_HOME', Path.home() / '.local/state')) / 'wallpaper-picker'
PICTURES = Path.home() / 'Pictures'
EXTENSIONS = {'.png', '.jpg', '.jpeg', '.webp', '.avif', '.bmp'}
BLOCK = re.compile(r'(?m)^\s*wallpaper\s*\{[^{}]*\}')


def notify(message, error=False):
    subprocess.run(['notify-send', '-a', 'Wallpaper Picker', '-u',
                    'critical' if error else 'normal', 'Wallpaper Picker', message],
                   check=False)


def active_wallpapers():
    result = subprocess.run(['hyprctl', 'hyprpaper', 'listactive'],
                            capture_output=True, text=True, check=True, timeout=5)
    return dict(line.split(': ', 1) for line in result.stdout.splitlines() if ': ' in line)


def monitor_list():
    result = subprocess.run(['hyprctl', 'monitors', '-j'], capture_output=True,
                            text=True, check=True, timeout=5)
    return [monitor for monitor in json.loads(result.stdout) if not monitor.get('disabled')]


def wallpapers(active=()):
    paths = set()
    for folder in (PICTURES / 'wallpapers', PICTURES / 'Wallpapers', PICTURES / 'Bing Wallpapers'):
        if folder.is_dir():
            paths.update(path.resolve() for path in folder.rglob('*')
                         if path.is_file() and path.suffix.lower() in EXTENSIONS)
    # Include the existing loose wallpaper files without listing screenshots or photos.
    for pattern in ('wall*', 'thumb-*'):
        paths.update(path.resolve() for path in PICTURES.glob(pattern)
                     if path.is_file() and path.suffix.lower() in EXTENSIONS)
    paths.update(Path(path).expanduser().resolve() for path in active if Path(path).is_file())
    return sorted(paths, key=lambda path: (path.stem.casefold(), str(path)))


def thumbnail(path):
    CACHE.mkdir(parents=True, exist_ok=True)
    stat = path.stat()
    key = hashlib.sha256(f'{path}:{stat.st_mtime_ns}:{stat.st_size}'.encode()).hexdigest()
    target = CACHE / f'{key}.png'
    if target.exists():
        return target
    with tempfile.NamedTemporaryFile(dir=CACHE, suffix='.png', delete=False) as output:
        temporary = Path(output.name)
    try:
        result = subprocess.run(['magick', str(path), '-auto-orient', '-thumbnail', '320x180^',
                                 '-gravity', 'center', '-extent', '320x180', str(temporary)],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=20)
        if result.returncode != 0:
            return None
        temporary.replace(target)
        return target
    except (OSError, subprocess.TimeoutExpired):
        return None
    finally:
        temporary.unlink(missing_ok=True)


def clean_label(value):
    return ''.join(char if char.isprintable() else ' ' for char in value)


def choose(rows, prompt, message, gallery=False):
    command = ['rofi', '-dmenu', '-i', '-no-custom', '-no-sort', '-format', 'i',
               '-sidebar-mode', 'false', '-p', prompt, '-mesg', message]
    if gallery:
        command += ['-show-icons', '-theme', str(ROOT / 'rofi/wallpaper-picker.rasi')]
    result = subprocess.run(command, input='\n'.join(rows) + '\n',
                            capture_output=True, text=True)
    if result.returncode != 0:
        return None
    try:
        index = int(result.stdout.strip())
    except ValueError:
        return None
    return index if 0 <= index < len(rows) else None


def config_value(value):
    # These characters are separators in Hyprpaper's IPC or configuration syntax.
    if not value or any(char in value for char in '\r\n\x00,#{}'):
        raise ValueError('Wallpaper paths and monitor names cannot contain commas, #, braces or newlines.')
    return value


def updated_config(text, selections):
    remaining = dict(selections)

    def replace(match):
        block = match.group()
        monitor = re.search(r'(?m)^\s*monitor\s*=\s*([^\n#]*)', block)
        name = monitor.group(1).strip() if monitor else ''
        if name not in selections:
            return block
        path = config_value(str(selections[name]))
        remaining.pop(name, None)
        for key, value in [('path', path), ('fit_mode', 'cover')]:
            pattern = rf'(?m)^([ \t]*{key}[ \t]*=[ \t]*)[^\n]*'
            if re.search(pattern, block):
                block = re.sub(pattern, lambda entry: entry[1] + value, block)
            else:
                block = block[:-1].rstrip() + f'\n    {key} = {value}\n}}'
        return block

    result = BLOCK.sub(replace, text)
    for monitor, path in remaining.items():
        result = result.rstrip() + (f'\n\nwallpaper {{\n    monitor = {config_value(monitor)}\n'
                                    f'    path = {config_value(str(path))}\n    fit_mode = cover\n}}\n')
    return result


def set_wallpaper(monitor, path):
    request = f'{config_value(monitor)},{config_value(str(path))},cover'
    result = subprocess.run(['hyprctl', 'hyprpaper', 'wallpaper', request],
                            capture_output=True, text=True, timeout=10)
    if result.returncode != 0 or result.stdout.strip().lower() not in ('', 'ok'):
        raise RuntimeError((result.stderr or result.stdout).strip() or 'Hyprpaper rejected the wallpaper.')
    if active_wallpapers().get(monitor) != str(path):
        raise RuntimeError(f'Hyprpaper did not apply the wallpaper to {monitor}.')


def apply_wallpaper(path, targets):
    path = path.expanduser().resolve(strict=True)
    if not path.is_file() or path.suffix.lower() not in EXTENSIONS:
        raise ValueError('Choose a supported image file.')
    config_value(str(path))
    for target in targets:
        config_value(target)
    STATE.mkdir(parents=True, exist_ok=True)
    with (STATE / 'apply.lock').open('w') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        previous = active_wallpapers()
        text = CONFIG.read_text()
        updated = updated_config(text, dict.fromkeys(targets, path))
        changed = []
        temporary = None
        try:
            for monitor in targets:
                # Include the attempted output in rollback if an IPC response is lost.
                changed.append(monitor)
                set_wallpaper(monitor, path)
            if updated != text:
                shutil.copy2(CONFIG, STATE / 'hyprpaper-before.conf')
                with tempfile.NamedTemporaryFile(mode='w', dir=CONFIG.parent, delete=False) as output:
                    temporary = Path(output.name)
                    output.write(updated)
                temporary.chmod(CONFIG.stat().st_mode & 0o777)
                temporary.replace(CONFIG)
        except Exception:
            for monitor in reversed(changed):
                if monitor in previous:
                    try:
                        set_wallpaper(monitor, previous[monitor])
                    except (OSError, RuntimeError, subprocess.SubprocessError):
                        pass
            raise
        finally:
            if temporary:
                temporary.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--list', action='store_true', help='List discovered wallpaper files.')
    parser.add_argument('--apply', type=Path, help='Apply an image without opening the picker.')
    parser.add_argument('--monitor', default='all', help='Output name for --apply, or all.')
    args = parser.parse_args()
    if args.list:
        for path in wallpapers():
            print(path)
        return
    monitors = monitor_list()
    if not monitors:
        raise RuntimeError('No active displays found.')
    if args.apply:
        targets = [m['name'] for m in monitors] if args.monitor == 'all' else [args.monitor]
        if not set(targets) <= {m['name'] for m in monitors}:
            raise ValueError('The selected display is not connected.')
        apply_wallpaper(args.apply, targets)
        return

    CACHE.mkdir(parents=True, exist_ok=True)
    with (CACHE / 'picker.lock').open('w') as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return
        current = active_wallpapers()
        paths = wallpapers(current.values())
        if not paths:
            raise ValueError('Add images to ~/Pictures/wallpapers, then open the picker again.')
        choices = ['All displays'] + [clean_label(f'{m["name"]} · {m.get("model", "Display")}')
                                     + (' · current' if m.get('focused') else '') for m in monitors]
        target = choose(choices, 'Display', 'Choose where to set the wallpaper') if len(monitors) > 1 else 1
        if target is None:
            return
        targets = [m['name'] for m in monitors] if target == 0 else [monitors[target - 1]['name']]
        with ThreadPoolExecutor(max_workers=4) as pool:
            previews = list(pool.map(thumbnail, paths))
        rows = []
        for path, preview in zip(paths, previews):
            label = clean_label(path.stem.replace('_', ' '))
            if str(path) in [current.get(name) for name in targets]:
                label += ' ✓'
            rows.append(label + ('\x00icon\x1f' + str(preview) if preview else ''))
        selected = choose(rows, 'Wallpaper', f'{choices[target]} · Enter to apply · Esc to cancel', gallery=True)
        if selected is not None:
            apply_wallpaper(paths[selected], targets)
            notify(f'{paths[selected].name} → {", ".join(targets)}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        print(f'Wallpaper Picker: {error}', file=sys.stderr)
        notify(str(error), error=True)
        sys.exit(1)
