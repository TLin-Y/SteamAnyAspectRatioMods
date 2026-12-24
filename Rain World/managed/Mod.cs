using System.IO;
using Menu;
using RWCustom;
using UnityEngine;

namespace RainWorldARFix
{
    public static class Canvas
    {
        public const float DesignWidth = 1366f;
        public const float DesignHeight = 768f;
        public static readonly Vector2 Design = new Vector2(DesignWidth, DesignHeight);

        public static Vector2 Game
        {
            get
            {
                Vector2 window = GameWindow.Size;
                float aspect = window.x / window.y;
                return new Vector2(Mathf.Max(DesignWidth, Mathf.Round(DesignHeight * aspect)), Mathf.Max(DesignHeight, Mathf.Round(DesignWidth / aspect)));
            }
        }

        public static void Set(Vector2 size)
        {
            Options options = Custom.rainWorld.options;
            if (Options.screenResolutions[options.resolution] == size && Futile.screen.pixelWidth == (int)size.x && Futile.screen.pixelHeight == (int)size.y)
                return;
            Options.screenResolutions[options.resolution] = size;
            Futile futile = Futile.instance;
            Futile.screen = new FScreen(futile._futileParams);
            futile.InitCamera(futile._camera, 1);
            if (futile.splitScreen)
                futile.InitCamera(futile._camera2, 2);
            futile._cameraImage.texture = Futile.screen.renderTexture;
            futile.UpdateScreenWidth((int)size.x);
            Futile.screen.renderTexture.filterMode = FilterMode.Point;
            Log.Write($"Canvas {size.x}x{size.y}");
        }

        public static void Present(Futile futile)
        {
            Vector2 window = GameWindow.Size;
            float imageAspect = (float)Futile.screen.pixelWidth / Futile.screen.pixelHeight;
            float windowAspect = window.x / window.y;
            float width = Mathf.Min(1f, imageAspect / windowAspect);
            float height = Mathf.Min(1f, windowAspect / imageAspect);
            RectTransform rect = futile._cameraImage.rectTransform;
            rect.anchorMin = new Vector2((1f - width) / 2f, (1f - height) / 2f);
            rect.anchorMax = new Vector2((1f + width) / 2f, (1f + height) / 2f);
            rect.offsetMin = Vector2.zero;
            rect.offsetMax = Vector2.zero;
        }
    }

    public static class Mod
    {
        static int frames;

        public static void Start()
        {
            Config.Load(Path.Combine(Entry.Folder, "RainWorld_ARFix.ini"));
            HudLayout.Centered = Config.HudCentered;
            TextLayout.Scale = Config.TextScale;
            SBCameraScroll.MainModOptions.camera_type.Value = Config.VanillaCamera ? "2-vanilla" : "1-position";
            SBCameraScroll.MainModOptions.dynamic_zoom.Value = Config.FillRoom ?? Canvas.Game.y > Canvas.DesignHeight;
            Log.Write($"Resolution={Config.Width}x{Config.Height}, Borderless={Config.Borderless}, FOV={Config.Fov}, FillRoom={SBCameraScroll.MainModOptions.dynamic_zoom.Value}, FillDarkRoom={OpenArea.Enabled}, RoomScroll={Config.RoomScroll}, VanillaCamera={Config.VanillaCamera}, HUDCentered={Config.HudCentered}, TextScale={Config.TextScale}, SkipIntro={Config.SkipIntro}, ToggleKey={Config.ToggleKey}");

            On.Options.OnLoadFinished += Options_OnLoadFinished;
            On.RainWorld.Update += RainWorld_Update;
            On.RainWorld.PostModsInit += RainWorld_PostModsInit;
            On.ProcessManager.PostSwitchMainProcess += ProcessManager_PostSwitchMainProcess;
            On.Futile.UpdateCameraPosition += Futile_UpdateCameraPosition;
            On.FScreen.ctor += FScreen_ctor;
            HudLayout.Install();
            TextLayout.Install();
            InGameMenuLayout.Install();
            if (Config.SkipIntro)
                On.Menu.IntroRoll.Update += IntroRoll_Update;
            if (Config.RoomScroll)
                SBCameraScroll.MainMod.OnEnable();
            Log.Write("Hooks installed.");
        }

        static void Options_OnLoadFinished(On.Options.orig_OnLoadFinished orig, Options self)
        {
            orig(self);
            GameWindow.Apply();
        }

        static void RainWorld_Update(On.RainWorld.orig_Update orig, RainWorld self)
        {
            orig(self);
            if (++frames % 60 == 0)
                GameWindow.MakeBorderless();
            if (Config.ToggleKey != KeyCode.None && Config.RoomScroll && Input.GetKeyDown(Config.ToggleKey) && self.processManager.currentMainLoop is RainWorldGame game)
                RoomZoom.Toggle(game);
        }

        static void RainWorld_PostModsInit(On.RainWorld.orig_PostModsInit orig, RainWorld self)
        {
            orig(self);
            Canvas.Set(Canvas.Design);
        }

        static void ProcessManager_PostSwitchMainProcess(On.ProcessManager.orig_PostSwitchMainProcess orig, ProcessManager self, ProcessManager.ProcessID id)
        {
            bool game = self.pendingProcess != null ? self.pendingProcess is RainWorldGame : id == ProcessManager.ProcessID.Game || id.value == "RandomizedGame";
            Canvas.Set(game ? Canvas.Game : Canvas.Design);
            orig(self, id);
        }

        static void Futile_UpdateCameraPosition(On.Futile.orig_UpdateCameraPosition orig, Futile self)
        {
            orig(self);
            Canvas.Present(self);
        }

        static void FScreen_ctor(On.FScreen.orig_ctor orig, FScreen self, FutileParams parameters)
        {
            orig(self, parameters);
            Options? options = Custom.rainWorld?.options;
            if (options == null)
                return;
            int height = Mathf.RoundToInt(options.ScreenSize.y);
            if (height == self.pixelHeight)
                return;
            self.pixelHeight = height;
            self.UpdateScreenOffset();
            self.renderTexture = new RenderTexture(self.pixelWidth * self.renderScale, self.pixelHeight * self.renderScale, 0);
        }

        static void IntroRoll_Update(On.Menu.IntroRoll.orig_Update orig, IntroRoll self)
        {
            orig(self);
            if (self.time > (self.forceWatchRoll ? 14.5f : 1f))
                self.GoToMenu();
        }
    }
}
