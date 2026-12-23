// Replaces AnyAspectRatioDecky/src/launch_options/steamLaunchOptions.ts in the desktop build.
import { LaunchCancelled } from "../../../AnyAspectRatioDecky/src/services/formatters";
import { confirmAction } from "../../../AnyAspectRatioDecky/src/services/modals";
import { t } from "../../../AnyAspectRatioDecky/src/i18n";
import { launchAction } from "./decky-api";

export type LaunchOptionsPlan = {
  appId: number;
  modId: string;
  gamePath: string;
  currentOptions: string;
  proposedOptions: string;
  canWrite: boolean;
  quitSteam: boolean;
};

export type LaunchOptionsUpdateResult = {
  currentOptions: string;
  updatedOptions: string;
};

export type LaunchOptionsRemovalResult = {
  hadRecord: boolean;
  changed: boolean;
  currentOptions: string;
  updatedOptions: string;
};

const confirmCloseSteam = (description: string) => confirmAction(t("Close Steam?"), description, t("Close Steam"));

export function readCurrentLaunchOptions(appId: number, gamePath = ""): Promise<string> {
  return launchAction("read", [appId, null, null, gamePath]);
}

export async function prepareLaunchOptions(
  appId: number,
  modId: string,
  requiredGroups: string[],
  _wrapper = "",
  gamePath = "",
): Promise<LaunchOptionsPlan> {
  const plan = await launchAction<{ currentOptions: string; proposedOptions: string; steamRunning?: boolean }>(
    "prepare", [appId, modId, requiredGroups, gamePath],
  );
  const quitSteam = !!plan.steamRunning;
  if (quitSteam && !await confirmCloseSteam(
    t("Applying this mod needs Steam closed, because Steam takes new launch options only while it is closed. Close Steam and go ahead?"),
  )) throw new LaunchCancelled();
  return { appId, modId, gamePath, currentOptions: plan.currentOptions, proposedOptions: plan.proposedOptions, canWrite: true, quitSteam };
}

export async function prepareLaunchRemoval(appId: number, modId: string, gamePath = ""): Promise<{ quitSteam: boolean } | null> {
  const { steamRunning } = await launchAction<{ steamRunning: boolean }>("plan_remove", [appId, modId, null, gamePath]);
  if (steamRunning && !await confirmCloseSteam(
    t("Removing this mod needs Steam closed, because Steam takes new launch options only while it is closed. Close Steam and go ahead?"),
  )) return null;
  return { quitSteam: steamRunning };
}

export function applyLaunchOptions(
  plan: LaunchOptionsPlan,
  requiredGroups: string[],
): Promise<LaunchOptionsUpdateResult> {
  return launchAction("apply", [plan.appId, plan.modId, requiredGroups, plan.gamePath, plan.quitSteam]);
}

export function removeLaunchOptions(appId: number, modId: string, gamePath = "", quitSteam = false): Promise<LaunchOptionsRemovalResult> {
  return launchAction("remove", [appId, modId, null, gamePath, quitSteam]);
}
