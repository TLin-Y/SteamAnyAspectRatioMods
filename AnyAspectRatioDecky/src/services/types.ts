export type SupportedGameReport = {
  steam_scan: {
    libraries_scanned: number;
    apps_scanned: number;
  };
  catalogued_mods: number;
  local_archive_count?: number;
  supported_games: {
    mod_id: string;
    mod_name: string;
    steam_app_id: string;
    app_name: string;
    steam_name?: string;
    game_path: string | null;
    executable_path: string;
    executable_found: boolean;
    file_status: "complete" | "partial" | "not_detected";
    files_present: string[];
    files_missing: string[];
    ini_path: string | null;
    ini_file: string | null;
    mod_files: string[];
    source_kind: string;
    wine_dll_overrides: string[];
    manual?: boolean;
    offline_only?: boolean;
    matched_by_executable?: boolean;
    update_available?: boolean;
    ambiguity_group?: string | null;
    match_locked?: boolean;
    log_files?: string[];
    display_tags?: string[];
    backup_files?: string[];
    download_page?: string;
    download_file?: string;
    resolution_mismatch?: { emulator?: string; resolution?: string };
    native_build?: "" | "linux" | "macos" | "unsure";
    runtime?: string;
    launch_wrapper?: string;
    needs_first_start?: boolean;
    installed_at?: number;
    excluded?: boolean;
  }[];
  warnings: string[];
};

export type PluginSettingsValues = {
  catalog_repository_url: string;
  catalog_ref: string;
  catalog_path: string;
  local_archive_dir: string;
};

export type PluginSettingsInfo = {
  settings: PluginSettingsValues & {
    offline_mode: boolean;
    ini_resolution_width: number;
    ini_resolution_height: number;
    ini_resolution_update_pending: boolean;
    custom_game_dirs: string[];
    /** [key, game name] of each game hidden from the Games list. */
    excluded_games?: [string, string][];
    /** "" follows the Steam / system language. */
    language: string;
  };
  defaults: Omit<PluginSettingsValues, "local_archive_dir"> & {
    ini_resolution_width: number;
    ini_resolution_height: number;
  };
  catalog: {
    origin: "cache" | "bundled";
    mod_count: number;
    fetched_at: string | null;
    warning: string | null;
  };
  local_archives: { count: number; warnings: string[] };
  self_update_enabled: boolean;
  paths: { data_dir: string; log_file: string };
};

export type PluginUpdateInfo = {
  installed_version: string;
  latest_version: string;
  update_available: boolean;
  download_url: string;
};

export type CreditsInfo = {
  mod_count: number;
  offline_mode: boolean;
  authors: {
    name: string;
    url: string;
    support: { label: string; url: string }[];
    external?: boolean;
    mod_count: number;
    mods: { id: string; name: string; applied: boolean }[];
  }[];
  pack: { file_count: number; size_bytes: number };
};

export type LaunchOptionsDisplay = {
  label: string;
  value: string;
};

export type SupportedGame = SupportedGameReport["supported_games"][number];

/** Games found in Settings > Game folders carry this in place of a Steam app id (CUSTOM_APP_ID in the scanner). */
export const isFolderGame = (game: SupportedGame) => game.steam_app_id === "custom";

/** Only the native Linux/macOS build is installed, which cannot load this Windows fix. */
export const needsWindowsBuild = (game: SupportedGame) =>
  (game.native_build === "linux" || game.native_build === "macos") && !game.launch_wrapper;

/** Apply waits for something the user does outside this app first. */
export const applyBlocked = (game: SupportedGame) => needsWindowsBuild(game) || !!game.needs_first_start;

export const gameName = (game: SupportedGame) => game.steam_name || game.app_name;

export type ModLogResult = { name: string; content: string; truncated: boolean } | { name: string; error: string };
