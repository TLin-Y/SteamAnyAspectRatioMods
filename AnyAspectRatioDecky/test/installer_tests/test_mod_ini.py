from dataclasses import replace
from unittest.mock import patch

from support.builders import archive_source, catalog_mod, loose_mod, mod, zip_bytes
from support.fakes import serving
from support.sandbox import GameTest

from helper.errors import PluginError
from installer.mod_ini import (
    read_mod_ini,
    IniResolution,
    rewrite_ini_resolution,
    update_existing_ini_resolution,
    write_mod_ini,
)
from scanner.mod_catalog import IniResolutionPair

PIXELS_AND_RATIO = (
    IniResolutionPair("Resolution", "Width", "Height", "pixels"),
    IniResolutionPair("TargetResolution", "TargetWidth", "TargetHeight", "pixels"),
    IniResolutionPair("Aspect", "AspectWidth", "AspectHeight", "ratio"),
)


class ResolutionTests(GameTest):
    def test_apply_writes_only_the_catalogued_pixel_and_ratio_fields(self) -> None:
        fix = mod(archive_source(), "fix.ini", ini_file="fix.ini", ini_resolution=PIXELS_AND_RATIO)
        original = (
            b"[Resolution]\r\nWidth = 1280\r\nHeight = 800 ; keep comment\r\n"
            b"\r\n[TargetResolution]\nTargetWidth=1280\nTargetHeight=800\n"
            b"\n[Ratio]\nTargetWidth=16.0\nTargetHeight=10.0\n"
            b"\n[SecondaryTarget]\nTargetWidth=3840\nTargetHeight=2160\n"
            b"\n[Unset]\nWidth=0\nHeight=0\n"
            b"\n[Replacement]\nReplaceWidth=1280\nReplaceHeight=720\n"
            b"\n[Aspect]\nAspectWidth=16\nAspectHeight=10\n"
        )
        expected = (
            original.replace(b"Width = 1280\r\n", b"Width = 1920\r\n", 1)
            .replace(b"Height = 800 ; keep", b"Height = 1080 ; keep", 1)
            .replace(b"TargetWidth=1280\nTargetHeight=800", b"TargetWidth=1920\nTargetHeight=1080", 1)
            .replace(b"AspectHeight=10", b"AspectHeight=9", 1)
        )
        with serving(zip_bytes({"fix.ini": original})):
            self.apply(fix, replace_existing_files=True, ini_resolution=(1920, 1080))
            self.assert_files({"fix.ini": expected})
            self.assertEqual([], self.remove(fix, ini_resolution=(1920, 1080)))
        self.assert_files({"fix.ini": None})

    def test_ratio_update_keeps_keys_decimals_and_every_other_byte(self) -> None:
        pair = IniResolutionPair("AspectRatio", "TargetWidth", "TargetHeight", "ratio")
        ori = replace(catalog_mod("ori-and-the-will-of-the-wisps"), ini_resolution=(pair,))
        original = b"\xef\xbb\xbf[AspectRatio]\r\nTargetWidth = 16.0 ; width\r\nTargetHeight = 10.0\r\n[FOV]\r\nFOVScale = 1.0\r\n"
        self.write({ori.ini_file: original})
        for (width, height), ratio in (((1920, 1080), (b"16.0", b"9.0")), ((1280, 800), (b"8.0", b"5.0"))):
            with self.subTest(resolution=(width, height)):
                self.assertEqual((True, True), update_existing_ini_resolution(ori, str(self.game), IniResolution(width, height, True)))
                self.assert_files({ori.ini_file: original.replace(b"TargetWidth = 16.0", b"TargetWidth = " + ratio[0])
                                   .replace(b"TargetHeight = 10.0", b"TargetHeight = " + ratio[1])})

    def test_rewrite_changes_nothing_but_a_single_valid_declared_value(self) -> None:
        string = (IniResolutionPair("UserSettings", "Resolution", "Resolution", "pixels_string"),)
        string_or_auto = (IniResolutionPair("UserSettings", "Resolution", "Resolution", "pixels_string_auto"),)
        custom = (IniResolutionPair("Custom Resolution", "Width", "Height", "pixels"),)
        other = b"[Patch:X]\nResolution=1x1\n"
        cases = (
            (catalog_mod("ffxvifix").ini_resolution, b"[Fix Resolution]\r\nWindowedResX = 0\r\nWindowedResY = 0\r\n", None),
            (custom, b"[Custom Resolution]\nWidth=1280\nWidth=invalid\nHeight=800\nTargetWidth=3840\nTargetHeight=2160\n",
             None),
            (string, b'[UserSettings]\nResolution="1280x800" ; comment\r\n' + other,
             b'[UserSettings]\nResolution="1920x1080" ; comment\r\n' + other),
            (string, b"[UserSettings]\nResolution=1280x800\n" + other, b"[UserSettings]\nResolution=1920x1080\n" + other),
            (string, b'[UserSettings]\nResolution="auto"\n' + other, None),
            (string_or_auto, b'[UserSettings]\nResolution="auto"\n' + other,
             b'[UserSettings]\nResolution="1920x1080"\n' + other),
            (string_or_auto, b"[UserSettings]\nResolution=1280x800\n" + other,
             b"[UserSettings]\nResolution=1920x1080\n" + other),
            (string, b'[UserSettings]\nResolution="1280x800\n' + other, None),
        )
        for pairs, before, after in cases:
            with self.subTest(before=before):
                self.assertEqual(after or before, rewrite_ini_resolution(before, 1920, 1080, pairs))

    def test_rewrite_keeps_screen_size_and_game_size_but_replaces_a_forced_one(self) -> None:
        pixels = (IniResolutionPair("Resolution", "Width", "Height", "pixels"),)
        ratio = (IniResolutionPair("Resolution", "Width", "Height", "ratio"),)
        cases = (
            (pixels, ("0", "0"), None),
            (pixels, ("1", "1"), None),
            (pixels, ("1280", "800"), ("1920", "1080")),
            (ratio, ("0", "0"), None),
            (ratio, ("1", "1"), None),
            (ratio, ("1.0", "1.0"), None),
            (ratio, ("16", "10"), ("16", "9")),
            (ratio, ("2", "1"), ("16", "9")),
        )
        for pairs, before, after in cases:
            with self.subTest(kind=pairs[0].kind, before=before):
                ini = "[Resolution]\nWidth = {}\nHeight = {}\n"
                expected = ini.format(*(after or before)).encode()
                self.assertEqual(expected, rewrite_ini_resolution(ini.format(*before).encode(), 1920, 1080, pairs))

    def test_a_chosen_size_also_replaces_zero_but_never_the_size_picked_in_the_game(self) -> None:
        pixels = (IniResolutionPair("Resolution", "Width", "Height", "pixels"),)
        ratio = (IniResolutionPair("Resolution", "Width", "Height", "ratio"),)
        ini = "[Resolution]\nWidth = {}\nHeight = {}\n"
        for pairs, before, after in (
            (pixels, ("0", "0"), ("1156", "720")),
            (pixels, ("1280", "0"), ("1156", "720")),
            (pixels, ("1280", "800"), ("1156", "720")),
            (pixels, ("1", "1"), ("1", "1")),
            (ratio, ("0", "0"), ("289", "180")),
            (ratio, ("1.0", "1.0"), ("1.0", "1.0")),
        ):
            with self.subTest(kind=pairs[0].kind, before=before):
                self.assertEqual(ini.format(*after).encode(),
                                 rewrite_ini_resolution(ini.format(*before).encode(), 1156, 720, pairs, forced=True))

    def test_without_a_forced_size_zero_comes_back_and_fixed_sizes_follow_the_screen(self) -> None:
        fix = mod(archive_source(), "fix.ini", ini_file="fix.ini", ini_resolution=PIXELS_AND_RATIO)
        fields = "[Resolution]\nWidth = {}\nHeight = {}\n[Aspect]\nAspectWidth = {}\nAspectHeight = {}\nFOV = {}\n"
        shipped = fields.format(0, 0, 16, 10, 1)
        for before, after in (
            (fields.format(1156, 720, 289, 180, 2), fields.format(0, 0, 16, 9, 2)),
            (fields.format(1, 1, 289, 180, 2), fields.format(1, 1, 16, 9, 2)),
            (fields.format(0, 0, 16, 9, 2), None),
        ):
            with self.subTest(before=before), serving(zip_bytes({"fix.ini": shipped})):
                self.write({"fix.ini": before})
                self.assertEqual((after is not None, True), update_existing_ini_resolution(fix, str(self.game), IniResolution(1920, 1080)))
                self.assert_files({"fix.ini": after or before})

    def test_an_ini_as_the_mod_came_is_never_called_modified(self) -> None:
        fix = mod(archive_source(), "fix.ini", ini_file="fix.ini", ini_resolution=PIXELS_AND_RATIO)
        shipped = "[Resolution]\nWidth = 0\nHeight = 0\n"
        self.write({"fix.ini": shipped})
        with serving(zip_bytes({"fix.ini": shipped})):
            self.assertEqual([], self.remove(fix, ini_resolution=(1156, 720, True)))

    def test_update_never_overwrites_a_concurrent_edit(self) -> None:
        fix = mod(archive_source(), "fix.ini", ini_file="fix.ini", ini_resolution=PIXELS_AND_RATIO)
        self.write({"fix.ini": "[Resolution]\nWidth=1280\nHeight=800\n"})
        edited = "[Resolution]\nWidth=1024\nHeight=768\n"
        with patch("utils.files.os.chmod", side_effect=lambda *_: self.write({"fix.ini": edited})):
            with self.assertRaisesRegex(ValueError, "changed during"):
                update_existing_ini_resolution(fix, str(self.game), IniResolution(1920, 1080, True))
        self.assert_files({"fix.ini": edited})

    def test_apply_keeps_the_original_ini_when_the_adjustment_fails(self) -> None:
        fix = mod(archive_source(), "fix.ini", ini_file="fix.ini", ini_resolution=PIXELS_AND_RATIO)
        original = b"[Resolution]\nWidth=1280\nHeight=800\n"
        failures = (
            patch("installer.mod_ini.rewrite_ini_resolution", side_effect=ValueError("unsupported format")),
            patch("utils.files.write_bytes_atomic", side_effect=PermissionError("read-only staging filesystem")),
        )
        for failure in failures:
            with self.subTest(failure=failure.attribute), serving(zip_bytes({"fix.ini": original})), failure:
                warnings: list[str] = []
                self.apply(fix, replace_existing_files=True, ini_resolution=(1920, 1080),
                           ini_adjustment_warnings=warnings)
                self.assertEqual(["Could not adjust fix.ini; the original INI was kept."], warnings)
                self.assert_files({"fix.ini": original})


class IniEditorTests(GameTest):
    def test_reads_and_atomically_writes_the_catalogued_ini(self) -> None:
        fix = loose_mod({"config/fix.ini": "source/fix.ini"}, ini_file="config/fix.ini")
        self.assertEqual(("", False), read_mod_ini(fix, str(self.game)))
        self.assertTrue(write_mod_ini(fix, str(self.game), "[Fix]\nEnabled=1\n"))
        with patch("utils.files.os.chmod", side_effect=PermissionError("unsupported")):
            self.assertFalse(write_mod_ini(fix, str(self.game), "[Fix]\nEnabled=0\n"))
        self.assertEqual(("[Fix]\nEnabled=0\n", True), read_mod_ini(fix, str(self.game)))
        self.assert_no_leftovers()

    def test_a_save_refuses_an_ini_deleted_or_changed_since_it_was_read(self) -> None:
        fix = loose_mod({"fix.ini": "source/fix.ini"}, ini_file="fix.ini")
        with self.assertRaisesRegex(PluginError, "no longer exists"):
            write_mod_ini(fix, str(self.game), "A=2\n", expected_content="A=1\n")
        self.assertEqual(("", False), read_mod_ini(fix, str(self.game)))
        self.write({"fix.ini": b"A=3\n"})
        with self.assertRaisesRegex(PluginError, "changed"):
            write_mod_ini(fix, str(self.game), "A=2\n", expected_content="A=1\n")
        self.assertEqual(("A=3\n", True), read_mod_ini(fix, str(self.game)))
        self.assert_no_leftovers()

    def test_rejects_an_oversized_ini_and_a_mod_without_one(self) -> None:
        fix = loose_mod({"fix.ini": "source/fix.ini"}, ini_file="fix.ini")
        with self.assertRaisesRegex(ValueError, "256 KiB"):
            write_mod_ini(fix, str(self.game), "x" * (256 * 1024 + 1))
        self.write({"fix.ini": b"x" * (256 * 1024 + 1)})
        with self.assertRaisesRegex(ValueError, "256 KiB"):
            read_mod_ini(fix, str(self.game))
        with self.assertRaisesRegex(ValueError, "does not define"):
            read_mod_ini(loose_mod({"fix.dll": "source/fix.dll"}), str(self.game))
