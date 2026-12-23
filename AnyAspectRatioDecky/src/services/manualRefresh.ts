// Opening the panel or the Games tab scans and fetches the catalog by itself; the manual buttons are an opt-in.
import { useSyncExternalStore } from "react";

const KEY = "AnyAspectRatio.manualRefresh";
const listeners = new Set<() => void>();

function stored(): boolean {
  try {
    return localStorage.getItem(KEY) === "1";
  } catch {
    return false;
  }
}

let chosen = stored();

export const manualRefreshShown = () => chosen;

export function setManualRefreshShown(shown: boolean) {
  chosen = shown;
  try {
    localStorage.setItem(KEY, shown ? "1" : "0");
  } catch {
    // Not saved across restarts; it still applies until then.
  }
  listeners.forEach((listener) => listener());
}

const subscribe = (listener: () => void) => {
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
  };
};

export const useManualRefresh = () => useSyncExternalStore(subscribe, manualRefreshShown);
