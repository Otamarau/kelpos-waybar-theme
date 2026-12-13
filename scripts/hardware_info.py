"""Hardware model headings for Waybar's Pango tooltips."""

from functools import cache
import html
from pathlib import Path
import re
import subprocess


def heading(model, vendor):
    colour = {'intel': '#66b3ff', 'amd': '#ff6666'}.get(vendor)
    text = f'<b>{html.escape(model)}</b>'
    return f'<span foreground="{colour}">{text}</span>' if colour else text


@cache
def cpu_heading():
    try:
        fields = dict(line.split(':', 1) for line in
                      Path('/proc/cpuinfo').read_text().split('\n\n', 1)[0].splitlines()
                      if ':' in line)
        fields = {key.strip(): value.strip() for key, value in fields.items()}
        model = fields.get('model name', 'CPU model unavailable')
        model = re.sub(r'\((?:R|TM)\)', '', model)
        vendor = {'GenuineIntel': 'intel', 'AuthenticAMD': 'amd'}.get(fields.get('vendor_id'))
        return heading(model, vendor)
    except OSError:
        return heading('CPU model unavailable', None)


@cache
def gpu_heading(device):
    device = Path(device)
    vendor = None
    try:
        vendor = {'0x8086': 'intel', '0x1002': 'amd'}.get((device / 'vendor').read_text().strip())
        # AMD's local driver database distinguishes models sharing a PCI ID.
        if vendor == 'amd':
            device_id = int((device / 'device').read_text(), 16)
            revision = int((device / 'revision').read_text(), 16)
            try:
                for line in Path('/usr/share/libdrm/amdgpu.ids').read_text().splitlines():
                    match = re.fullmatch(r'\s*([0-9A-Fa-f]+),\s*([0-9A-Fa-f]+),\s*(.+)', line)
                    if match and (int(match[1], 16), int(match[2], 16)) == (device_id, revision):
                        return heading(match[3].strip(), vendor)
            except OSError:
                pass
        result = subprocess.run(['lspci', '-vmm', '-s', device.resolve().name],
                                capture_output=True, text=True, check=True, timeout=2)
        for line in result.stdout.splitlines():
            if line.startswith('Device:'):
                model = line.split(':', 1)[1].strip()
                if vendor == 'amd' and not model.startswith('AMD'):
                    model = 'AMD ' + model
                elif vendor == 'intel' and not model.startswith('Intel'):
                    model = 'Intel ' + model
                return heading(model, vendor)
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    return heading('GPU model unavailable', vendor)
