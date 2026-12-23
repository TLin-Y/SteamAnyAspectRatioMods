import threading
from unittest.mock import patch

from support.plugin import PluginTest

from store.plugin_store import Settings


class CatalogRefreshTests(PluginTest):
    """Opening the panel fetches the newest catalog, at most every few seconds and never offline."""

    def test_the_panel_fetches_the_catalog_at_most_every_few_seconds(self) -> None:
        with patch.object(self.main, "_fetch_online_catalog", return_value=True) as fetch:
            self.assertEqual({"refreshed": True, "changed": True}, self.call("refresh_catalog"))
            self.assertEqual({"refreshed": False, "changed": False}, self.call("refresh_catalog"))
            self.assertEqual(1, fetch.call_count)
            self.plugin._catalog_refreshed_at -= self.main.CATALOG_REFRESH_INTERVAL
            self.call("refresh_catalog")
            self.assertEqual(2, fetch.call_count)

    def test_offline_mode_and_a_failed_fetch_change_nothing(self) -> None:
        self.store.save_settings(Settings(offline_mode=True))
        with patch.object(self.main, "_fetch_online_catalog") as fetch:
            self.assertEqual({"refreshed": False, "changed": False}, self.call("refresh_catalog"))
            fetch.assert_not_called()
        self.store.save_settings(Settings())
        with patch.object(self.main, "_fetch_online_catalog", side_effect=OSError("no network")):
            self.assertEqual({"refreshed": False, "changed": False}, self.call("refresh_catalog"))

    def test_offline_mode_shows_readme_images_as_text_but_keeps_badges(self) -> None:
        readme = "![Demo](https://raw.githubusercontent.com/a/b/main/demo.jpg)\n![Ko-fi](https://img.shields.io/badge/Ko--fi-Me-red)"
        mod_id = next(iter(self.plugin._scan().mods))
        with patch.object(self.main, "fetch_mod_readme", return_value=readme):
            self.assertEqual(readme, self.call("get_mod_readme", mod_id)["content"])
            self.store.save_settings(Settings(offline_mode=True))
            self.assertEqual(
                "Demo\n![Ko-fi](https://img.shields.io/badge/Ko--fi-Me-red)", self.call("get_mod_readme", mod_id)["content"],
            )

    def test_a_refresh_running_on_another_thread_is_waited_for(self) -> None:
        """The desktop app calls from several threads, each with its own event loop."""
        started, release = threading.Event(), threading.Event()

        def slow_fetch(store) -> bool:
            started.set()
            release.wait(5)
            return True

        first: list[dict] = []
        with patch.object(self.main, "_fetch_online_catalog", side_effect=slow_fetch) as fetch:
            worker = threading.Thread(target=lambda: first.append(self.call("refresh_catalog")))
            worker.start()
            self.assertTrue(started.wait(5))
            threading.Timer(0.1, release.set).start()
            self.assertEqual({"refreshed": False, "changed": False}, self.call("refresh_catalog"))
            worker.join(5)
        self.assertEqual([{"refreshed": True, "changed": True}], first)
        self.assertEqual(1, fetch.call_count)
        self.assertFalse(self.main._catalog_lock.locked())
