import json
import re
import unittest

from support.sandbox import PLUGIN_ROOT

SOURCE = PLUGIN_ROOT / "src"
# The desktop app's own screens use the same locale files; that folder is absent in the store export.
DESKTOP_SOURCE = PLUGIN_ROOT.parent / "AnyAspectRatioDesktop" / "web" / "src"
LOCALES = SOURCE / "i18n" / "locales"
CALL = re.compile(r'\bt\(\s*"((?:[^"\\]|\\.)*)"')
PLACEHOLDER = re.compile(r"\{(\w+)\}")


def languages() -> list[str]:
    frontend = (SOURCE / "i18n" / "index.ts").read_text(encoding="utf-8")
    return re.findall(r'\{ code: "([\w-]+)", name:', frontend)


def source_texts() -> set[str]:
    texts = set()
    for path in [path for root in (SOURCE, DESKTOP_SOURCE) for path in root.rglob("*.ts*")]:
        texts.update(json.loads(f'"{match}"') for match in CALL.findall(path.read_text(encoding="utf-8")))
    return texts


class LocaleTests(unittest.TestCase):
    def test_every_language_has_a_complete_locale_file(self) -> None:
        texts = source_texts()
        self.assertGreater(len(texts), 100)
        self.assertEqual(languages()[0], "en")
        for code in languages()[1:]:
            with self.subTest(language=code):
                translations = json.loads((LOCALES / f"{code}.json").read_text(encoding="utf-8"))
                self.assertEqual(sorted(texts - translations.keys()), [], "missing translations")
                self.assertEqual(sorted(translations.keys() - texts), [], "texts no longer in the code")
                for text, translation in translations.items():
                    self.assertTrue(translation.strip(), text)
                    self.assertEqual(
                        sorted(PLACEHOLDER.findall(translation)), sorted(PLACEHOLDER.findall(text)), text,
                    )

    def test_each_locale_file_is_a_listed_language(self) -> None:
        files = sorted(path.stem for path in LOCALES.glob("*.json"))
        self.assertEqual(files, sorted(languages()[1:]))


if __name__ == "__main__":
    unittest.main()
