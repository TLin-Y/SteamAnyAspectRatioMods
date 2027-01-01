"""Keep catalog.json and the main README's game table up to date and in step.

Archive sources get the zip's "sha256": the plugin verifies the download and keys its cache on it,
so run this after changing any mod zip and commit the catalog with it. They also get "files_sha256", the
version of the installed files (see installer/file_versions.py). Loose-file sources
("files"/"directory") get "file_hashes", one checksum per installed file, verified after download.
Both list the games in the same order. The README takes each game's name, "(Offline)" mark and zip link from the
catalog; a new zip also sets the release date to today. A game that is in only one of the two is an error.
Files that a mod no longer has get into its "retired_files" (see retired_files.py); --check does not look at those,
as a release build has no history.
Also sets the mod count in the README's static "Game mods" badge.

Usage: python scripts/update_catalog_hashes.py [--check]
  --check   change nothing; exit 1 when anything is missing, stale or out of order
"""

import hashlib
import json
import re
import sys
import zipfile
from datetime import date
from pathlib import Path
from urllib.parse import quote, unquote

PLUGIN_ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(PLUGIN_ROOT), str(PLUGIN_ROOT / "scripts")]

from retired_files import retired_files  # noqa: E402

from installer.file_versions import combined_sha256, fixed_files  # noqa: E402
from scanner.mod_catalog import ModDefinition, load_mod_catalog  # noqa: E402

REPOSITORY_ROOT = PLUGIN_ROOT.parent
CATALOG_PATH = PLUGIN_ROOT / "catalog.json"
README_PATH = REPOSITORY_ROOT / "README.md"

ZIP_PATH_LINE = re.compile(r'^(\s*)"path":\s*"([^"]+\.zip)"(,?)\s*$')
HASH_LINE = re.compile(r'^\s*"(?:files_)?sha256":')
LOOSE_KIND_LINE = re.compile(r'^(\s*)"kind":\s*"(files|directory)",\s*$')
FILE_HASHES_START = re.compile(r'^\s*"file_hashes":\s*\{')
FILE_HASHES_END = re.compile(r"^\s*\},?\s*$")
STEAM_LINK = re.compile(r"store\.steampowered\.com/app/(\d+)")
ZIP_LINK = re.compile(r"\[v[^\]]*\]\(\./(.+\.zip)\)")
MOD_COUNT_BADGE = re.compile(r"(https://img\.shields\.io/badge/Game%20mods-)\d+(-)")


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def archive_files_sha256(mod: dict) -> str:
    source = mod["source"]
    prefix = f"{source['destination']}/" if source.get("destination") else ""
    with zipfile.ZipFile(REPOSITORY_ROOT / source["path"]) as archive:
        members = {name.replace("\\", "/"): name for name in archive.namelist()}
        return combined_sha256({
            path: hashlib.sha256(archive.read(members[path.removeprefix(prefix)])).hexdigest()
            for path in fixed_files(mod["files"])
        })


def loose_file_hashes(catalog: dict) -> list[dict[str, str]]:
    """Per installed file checksums for each files/directory source, in catalog order."""
    result = []
    for mod in catalog["mods"]:
        source = mod["source"]
        if source["kind"] == "files":
            pairs = [(item["destination"], item["path"]) for item in source["files"]]
        elif source["kind"] == "directory":
            pairs = [(path, f"{source['path']}/{path}") for path in mod["files"]]
        else:
            continue
        hashes = {}
        for installed, repository_path in pairs:
            path = REPOSITORY_ROOT / repository_path
            if not path.is_file():
                raise SystemExit(f"Missing mod file: {repository_path}")
            hashes[installed] = file_sha256(path)
        result.append(hashes)
    return result


def _without_file_hashes(lines: list[str]) -> list[str]:
    kept, skipping = [], False
    for line in lines:
        if skipping:
            skipping = not FILE_HASHES_END.match(line)
        elif FILE_HASHES_START.match(line):
            skipping = True
        else:
            kept.append(line)
    return kept


def updated_catalog_text(text: str) -> str:
    newline = "\r\n" if "\r\n" in text else "\n"
    catalog = json.loads(text)
    loose_hashes = iter(loose_file_hashes(catalog))
    archives = iter([mod for mod in catalog["mods"] if mod["source"]["kind"] == "archive"])
    lines = [line for line in _without_file_hashes(text.splitlines()) if not HASH_LINE.match(line)]
    output: list[str] = []
    for index, line in enumerate(lines):
        kind = LOOSE_KIND_LINE.match(line)
        if kind is not None:
            indent = kind.group(1)
            hashes = list(next(loose_hashes).items())
            output.append(line)
            output.append(f'{indent}"file_hashes": {{')
            output.extend(
                f'{indent}  {json.dumps(path)}: "{digest}"{"," if position < len(hashes) - 1 else ""}'
                for position, (path, digest) in enumerate(hashes)
            )
            output.append(f"{indent}}},")
            continue
        match = ZIP_PATH_LINE.match(line)
        if match is None:
            output.append(line)
            continue
        indent, zip_path, _ = match.groups()
        archive = REPOSITORY_ROOT / zip_path
        if not archive.is_file():
            raise SystemExit(f"Missing archive: {zip_path}")
        # The hash follows the path; it only takes a trailing comma when more keys come after it.
        more_keys = not lines[index + 1].lstrip().startswith("}")
        output.append(f'{indent}"path": "{zip_path}",')
        mod = next(archives, None)
        if mod is None or mod["source"]["path"] != zip_path:
            raise SystemExit(f"Write \"path\" of every archive on a line of its own: lost track at {zip_path}")
        digests = {"sha256": file_sha256(archive), "files_sha256": archive_files_sha256(mod)}
        written = [f'{indent}"{key}": "{digest}"' for key, digest in digests.items() if digest]
        output.append(",\n".join(written).replace("\n", newline) + ("," if more_keys else ""))
    if left := next(archives, None):
        raise SystemExit(f"Write \"path\" of every archive on a line of its own: {left['id']}")
    return newline.join(output) + (newline if text.endswith("\n") else "")


def game_order(name: str) -> list[tuple[int, int, str]]:
    """Alphabetical without signs and capitals, numbers by value: Nioh 2, Nioh 10, Nioh: Complete Edition."""
    words = re.findall(r"\d+|[^\W\d]+", name.casefold().replace("'", "").replace("\u2019", ""))
    return [(0, int(word), "") if word.isdigit() else (1, 0, word) for word in words]


def sorted_catalog_text(text: str) -> str:
    """The entries of every list in the order of their names, each kept as it is written."""
    def sort(match: re.Match[str]) -> str:
        entries = re.findall(r"^    \{\r?\n.*?^    \}", match[2], re.MULTILINE | re.DOTALL)
        entries.sort(key=lambda entry: game_order(json.loads(entry)["name"]))
        return match[1] + f",{newline}".join(entries) + match[3]

    newline = "\r\n" if "\r\n" in text else "\n"
    ordered = re.sub(r'(^  "(?:mods|author_downloads)": \[\r?\n)(.*?)(\r?\n  \])', sort, text, flags=re.MULTILINE | re.DOTALL)
    before, after = json.loads(text), json.loads(ordered)
    for key in ("mods", "author_downloads"):
        if sorted(map(json.dumps, before.get(key, []))) != sorted(map(json.dumps, after.get(key, []))):
            raise SystemExit(f"Could not sort {key} in catalog.json: is an entry indented differently?")
    return ordered


def with_retired_files(text: str, retired: dict[str, dict[str, list[str]]]) -> str:
    newline = "\r\n" if "\r\n" in text else "\n"
    output: list[str] = []
    mod_id = ""
    for line in text.splitlines():
        if line.startswith('      "id": '):
            mod_id = json.loads(line.strip().rstrip(",").partition(": ")[2])
        if line.startswith('      "retired_files": '):
            continue
        output.append(line)
        if line.startswith('      "install_dir": ') and mod_id in retired:
            output.append(f'      "retired_files": {json.dumps(retired[mod_id], ensure_ascii=False)},')
    return newline.join(output) + (newline if text.endswith("\n") else "")


def _table_row(row: str, mods: dict[str, ModDefinition]) -> tuple[str, str]:
    """The row brought up to date with its catalog entry, and that entry's id."""
    cells = [cell.strip() for cell in row.strip().strip("|").split("|")]
    app = STEAM_LINK.search(cells[2])
    mod = mods.get(app[1] if app else cells[0])
    if mod is None:
        raise SystemExit(f"README.md lists a game the catalog does not have: {cells[0]}")
    cells[0] = _game(mod) + (" (Offline)" if mod.offline_only else "")
    link = ZIP_LINK.fullmatch(cells[3])
    if link and mod.source.path and unquote(link[1]) != mod.source.path:
        cells[3], cells[4] = f"[v{mod.version}](./{quote(mod.source.path)})", date.today().isoformat()
    return f"| {' | '.join(cells)} |", mod.mod_id


def _game(mod: ModDefinition) -> str:
    return mod.name.rsplit(" - ", 1)[0]


def updated_readme_text(text: str, mods: tuple[ModDefinition, ...]) -> str:
    updated, found = MOD_COUNT_BADGE.subn(rf"\g<1>{len(mods)}\g<2>", text)
    if found != 1:
        raise SystemExit(f"Expected one Game mods badge in README.md, found {found}")
    lines = updated.splitlines(keepends=True)
    start = next(index for index, line in enumerate(lines) if line.startswith("| Game |")) + 2
    end = next(index for index in range(start, len(lines) + 1) if index == len(lines) or not lines[index].startswith("|"))
    # Games without a Steam page all have the id 0: they are found by name.
    by_app = {mod.steam_app_id if mod.steam_app_id != "0" else _game(mod): mod for mod in mods}
    rows = [_table_row(line, by_app) for line in lines[start:end]]
    if missing := {mod.mod_id for mod in mods} - {mod_id for _, mod_id in rows}:
        raise SystemExit(f"README.md has no row for: {', '.join(sorted(missing))}")
    rows.sort(key=lambda row: game_order(row[0].split("|")[1]))
    newline = "\r\n" if lines[start].endswith("\r\n") else "\n"
    return "".join([*lines[:start], *(row + newline for row, _ in rows), *lines[end:]])


def _rewrite(path: Path, transform, check: bool) -> bool:
    original = path.read_bytes().decode("utf-8")
    updated = transform(original)
    if updated == original:
        return False
    if not check:
        path.write_bytes(updated.encode("utf-8"))
    return True


def update(check: bool = False) -> bool:
    """Rewrite the catalog and the README; returns True when either changed (or would with check=True)."""
    def updated(text: str) -> str:
        if not check:
            text = with_retired_files(text, retired_files(json.loads(text)))
        return updated_catalog_text(sorted_catalog_text(text))

    catalog_changed = _rewrite(CATALOG_PATH, updated, check)
    mods = load_mod_catalog(CATALOG_PATH)
    readme_changed = _rewrite(README_PATH, lambda text: updated_readme_text(text, mods), check)
    return catalog_changed or readme_changed


def main() -> None:
    check = "--check" in sys.argv[1:]
    changed = update(check)
    if check and changed:
        raise SystemExit("catalog.json or the README game table is stale or out of order: run scripts/update_catalog_hashes.py")
    print("catalog.json and the README game table " + ("updated" if changed else "are up to date"))


if __name__ == "__main__":
    main()
