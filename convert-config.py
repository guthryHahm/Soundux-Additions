#!/usr/bin/env python3
"""Convert a Soundux config in place. Close Soundux first. Original saved as .bak."""
import argparse
import json
import shutil
from pathlib import Path, PurePosixPath, PureWindowsPath
from tempfile import NamedTemporaryFile

# Windows virtual key, X11 evdev keycode, Windows label, XKB label (US keyboard).
KEYS = [
    (2, 3, 'Right Mouse', 'KEY_3'), (4, 2, 'Middle Mouse', 'KEY_2'),
    (8, 22, 'Backspace', 'BackSpace'), (9, 23, 'Tab', 'Tab'), (13, 36, 'Enter', 'Return'),
    (19, 127, 'Pause', 'Pause'), (20, 66, 'Caps Lock', 'Caps_Lock'),
    (27, 9, 'Esc', 'Escape'), (32, 65, 'Space', 'space'),
    (33, 112, 'Page Up', 'Prior'), (34, 117, 'Page Down', 'Next'),
    (35, 115, 'End', 'End'), (36, 110, 'Home', 'Home'), (37, 113, 'Left', 'Left'),
    (38, 111, 'Up', 'Up'), (39, 114, 'Right', 'Right'), (40, 116, 'Down', 'Down'),
    (44, 107, 'Print Screen', 'Print'), (45, 118, 'Insert', 'Insert'), (46, 119, 'Delete', 'Delete'),
    (91, 133, 'Left Windows', 'Super_L'), (92, 134, 'Right Windows', 'Super_R'),
    (93, 135, 'Application', 'Menu'), (106, 63, 'Num *', 'KP_Multiply'),
    (107, 86, 'Num +', 'KP_Add'), (109, 82, 'Num -', 'KP_Subtract'),
    (110, 91, 'Num Del', 'KP_Delete'), (111, 106, 'Num /', 'KP_Divide'),
    (144, 77, 'Num Lock', 'Num_Lock'), (145, 78, 'Scroll Lock', 'Scroll_Lock'),
    (160, 50, 'Shift', 'Shift_L'), (161, 62, 'Right Shift', 'Shift_R'),
    (162, 37, 'Ctrl', 'Control_L'), (163, 105, 'Right Ctrl', 'Control_R'),
    (164, 64, 'Alt', 'Alt_L'), (165, 108, 'Right Alt', 'Alt_R'),
    (186, 47, ';', 'semicolon'), (187, 21, '=', 'equal'), (188, 59, ',', 'comma'),
    (189, 20, '-', 'minus'), (190, 60, '.', 'period'), (191, 61, '/', 'slash'),
    (192, 49, '`', 'grave'), (219, 34, '[', 'bracketleft'), (220, 51, '\\', 'backslash'),
    (221, 35, ']', 'bracketright'), (222, 48, "'", 'apostrophe'),
]
for row, start in [('1234567890', 10), ('QWERTYUIOP', 24), ('ASDFGHJKL', 38), ('ZXCVBNM', 52)]:
    KEYS.extend((ord(key), code, key, key.lower()) for code, key in enumerate(row, start))
for i, code in enumerate([*range(67, 77), 95, 96], 1):
    KEYS.append((111 + i, code, f'F{i}', f'F{i}'))
for i, name in enumerate('Insert End Down Next Left Begin Right Home Up Prior'.split()):
    KEYS.append((96 + i, [90, 87, 88, 89, 83, 84, 85, 79, 80, 81][i], f'Num {i}', 'KP_' + name))


def convert(config, mount, linux, drive):
    settings = config['settings']
    tabs = config['data']['tabs']
    sounds = [sound for tab in tabs for sound in tab['sounds']]
    paths = [(item, 'path') for item in tabs + sounds]
    if settings.get('rollingRecordingPath'):
        paths.append((settings, 'rollingRecordingPath'))

    # Some Windows exports already have manually replaced paths.
    windows_labels = {vk: label for vk, _, label, _ in KEYS}
    windows_paths = any(PureWindowsPath(item[key]).drive for item, key in paths)
    windows = windows_paths
    if not windows:
        windows = any(len(s.get('hotkeys', [])) == 1 and s.get('hotkeySequence')
                      == windows_labels.get(s['hotkeys'][0], False) for s in sounds)
    if not paths and not windows:
        windows = any('VB-Audio' in output for output in settings.get('outputs', []))
        if not windows:
            return False
    if (linux and not windows) or (not linux and windows_paths):
        return False

    mount = PurePosixPath(mount)
    if not mount.is_absolute():
        raise ValueError('Use an absolute Linux mount point, e.g. /mnt/windows')
    root = PureWindowsPath(drive.rstrip(':') + ':/')
    for item, key in paths:
        path = item[key]
        if linux and PureWindowsPath(path).drive:
            item[key] = str(mount / PureWindowsPath(path).relative_to(root))
        elif not linux:
            item[key] = str(root / PurePosixPath(path).relative_to(mount))

    if windows and not linux:  # Only the paths needed converting.
        return True

    mapping = {vk: (x, xl) for vk, x, wl, xl in KEYS} if linux else {x: (vk, wl) for vk, x, wl, xl in KEYS}
    if linux:
        mapping.update({16: mapping[160], 17: mapping[162], 18: mapping[164]})

    def translate(keys):
        return [mapping[key][0] for key in keys]

    for sound in sounds:
        keys = sound.get('hotkeys', [])
        sound['hotkeySequence'] = ' + '.join(mapping[k][1] for k in keys)
        sound['hotkeys'] = translate(keys)
        if 'hotkeyLayouts' in sound:
            sound['hotkeyLayouts'] = [translate(layout) for layout in sound['hotkeyLayouts']]
    for key in ('stopHotkey', 'pushToTalkKeys', 'randomPitchHotkey', 'rollingRecordingHotkey'):
        if key in settings:
            settings[key] = translate(settings[key])
    settings.update(outputs=['Discord'] if linux else [], audioBackend=1 if linux else 2,
                    allowMultipleOutputs=False, useAsDefaultDevice=False)
    return True


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument('-l', '--linux', action='store_true')
    target.add_argument('-w', '--windows', action='store_true')
    parser.add_argument('file', type=Path)
    parser.add_argument('mount', help='Linux mount point of the Windows drive')
    parser.add_argument('--drive', default='C:', help='Windows drive letter (default C:)')
    args = parser.parse_args()
    path = args.file.resolve()
    try:
        data = json.loads(path.read_bytes())
        if not convert(data, args.mount, args.linux, args.drive):
            print('Already in the requested format. No changes.')
        else:
            backup = Path(str(path) + '.bak')
            if not backup.exists():
                shutil.copy2(path, backup)
            with NamedTemporaryFile('w', encoding='utf-8', dir=path.parent, delete=False) as tmp:
                json.dump(data, tmp, ensure_ascii=False)
            Path(tmp.name).replace(path)
            print(f'Converted {path}. Original backup: {backup}')
    except (ValueError, KeyError, OSError) as error:
        parser.error(f'Cannot convert path, field or keycode: {error}')
