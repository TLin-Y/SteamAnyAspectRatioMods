import unittest

from support.builders import archive_source, mod

from scanner.mod_catalog import ModCredit, SupportLink, summarize_credits

KOFI = SupportLink("Ko-fi", "https://ko-fi.com/someone")
PAGE = SupportLink("Game A", "https://example.com/someone")


class CreditTests(unittest.TestCase):
    def test_one_author_credited_differently_is_listed_once_with_every_link_once(self) -> None:
        first = mod(archive_source(), "a.asi", mod_id="a", credits=(ModCredit("Someone", "", (PAGE, KOFI)),))
        second = mod(archive_source(), "b.asi", mod_id="b", credits=(ModCredit("someone", "https://example.com", (KOFI,)),))
        owner = mod(archive_source(), "c.asi", mod_id="c", credits=(ModCredit("TLin-Y"),))
        authors = summarize_credits((first, second, owner), frozenset({"b"}))
        self.assertEqual(["TLin-Y", "Someone"], [author["name"] for author in authors])
        someone = authors[1]
        self.assertEqual("https://example.com", someone["url"])
        self.assertEqual([{"label": "Game A", "url": PAGE.url}, {"label": "Ko-fi", "url": KOFI.url}], someone["support"])
        self.assertEqual((2, ["b", "a"]), (someone["mod_count"], [entry["id"] for entry in someone["mods"]]))


if __name__ == "__main__":
    unittest.main()
