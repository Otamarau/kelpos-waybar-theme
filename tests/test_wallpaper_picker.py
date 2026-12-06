import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest import mock


ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('wallpaper_picker', ROOT / 'scripts/wallpaper-picker.py')
picker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(picker)

CONFIG = '''# Keep this comment and the splash setting.
splash = false
wallpaper {
    monitor = DP-1
    path = /pictures/first.jpg
    fit_mode = contain
}

wallpaper {
    monitor = DP-2
    path = /pictures/second.jpg
    fit_mode = cover
}
'''


class WallpaperPickerTests(unittest.TestCase):
    def test_empty_ipc_success_requires_confirmed_wallpaper(self):
        with mock.patch.object(picker.subprocess, 'run', return_value=mock.Mock(returncode=0, stdout='', stderr='')), \
                mock.patch.object(picker, 'active_wallpapers', return_value={'DP-1': '/pictures/new.jpg'}) as active:
            picker.set_wallpaper('DP-1', Path('/pictures/new.jpg'))
            active.return_value = {'DP-1': '/pictures/old.jpg'}
            with self.assertRaises(RuntimeError):
                picker.set_wallpaper('DP-1', Path('/pictures/new.jpg'))

    def test_changes_only_selected_display(self):
        result = picker.updated_config(CONFIG, {'DP-1': Path('/pictures/new image.jpg')})
        self.assertIn('path = /pictures/new image.jpg', result)
        self.assertIn('splash = false', result)
        self.assertTrue(result.startswith('# Keep this comment'))
        self.assertEqual(result[result.index('wallpaper {\n    monitor = DP-2'):],
                         CONFIG[CONFIG.index('wallpaper {\n    monitor = DP-2'):])
        self.assertNotIn('fit_mode = contain', result)

    def test_adds_new_monitor_without_losing_existing_ones(self):
        result = picker.updated_config(CONFIG, {'HDMI-A-1': Path('/pictures/third.jpg')})
        self.assertTrue(result.startswith(CONFIG.rstrip()))
        self.assertEqual(result.count('monitor = HDMI-A-1'), 1)
        self.assertEqual(picker.updated_config(result, {'HDMI-A-1': Path('/pictures/third.jpg')}), result)

    def test_rejects_config_or_ipc_separators(self):
        for value in ('/pictures/a,b.jpg', '/pictures/a#b.jpg', '/pictures/a\nmonitor = DP-2'):
            with self.assertRaises(ValueError):
                picker.updated_config(CONFIG, {'DP-1': Path(value)})

    def test_cancel_does_not_apply(self):
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(picker, 'CACHE', Path(directory)), \
                mock.patch.object(picker, 'monitor_list', return_value=[{'name': 'DP-1'}, {'name': 'DP-2'}]), \
                mock.patch.object(picker, 'active_wallpapers', return_value={}), \
                mock.patch.object(picker, 'wallpapers', return_value=[Path('/pictures/a.jpg')]), \
                mock.patch.object(picker, 'choose', return_value=None), \
                mock.patch.object(picker, 'apply_wallpaper') as apply, \
                mock.patch('sys.argv', ['wallpaper-picker']):
            picker.main()
            apply.assert_not_called()

    def test_success_persists_and_backs_up_previous_config(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            config = root / 'hyprpaper.conf'
            config.write_text(CONFIG)
            image = root / 'image.jpg'
            image.write_bytes(b'image')
            with mock.patch.object(picker, 'CONFIG', config), \
                    mock.patch.object(picker, 'STATE', root / 'state'), \
                    mock.patch.object(picker, 'active_wallpapers', return_value={'DP-1': '/pictures/first.jpg'}), \
                    mock.patch.object(picker, 'set_wallpaper') as setter:
                picker.apply_wallpaper(image, ['DP-1'])
                setter.assert_called_once_with('DP-1', image)
            self.assertEqual((root / 'state/hyprpaper-before.conf').read_text(), CONFIG)
            self.assertIn(str(image), config.read_text())
            self.assertIn('/pictures/second.jpg', config.read_text())

    def test_partial_failure_restores_outputs_and_does_not_persist(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            config = root / 'hyprpaper.conf'
            config.write_text(CONFIG)
            image = root / 'image.jpg'
            image.write_bytes(b'image')
            previous = {'DP-1': '/pictures/first.jpg', 'DP-2': '/pictures/second.jpg'}
            with mock.patch.object(picker, 'CONFIG', config), \
                    mock.patch.object(picker, 'STATE', root / 'state'), \
                    mock.patch.object(picker, 'active_wallpapers', return_value=previous), \
                    mock.patch.object(picker, 'set_wallpaper', side_effect=[None, RuntimeError('failed'), None, None]) as setter:
                with self.assertRaises(RuntimeError):
                    picker.apply_wallpaper(image, ['DP-1', 'DP-2'])
                self.assertEqual(setter.call_args_list[-2:], [
                    mock.call('DP-2', previous['DP-2']), mock.call('DP-1', previous['DP-1'])])
            self.assertEqual(config.read_text(), CONFIG)


if __name__ == '__main__':
    unittest.main()
