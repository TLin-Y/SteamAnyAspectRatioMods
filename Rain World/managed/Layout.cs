using System;
using System.Collections.Generic;
using Menu;
using RWCustom;
using UnityEngine;

namespace RainWorldARFix
{
    public static class VirtualScreen
    {
        static readonly Stack<Vector2> saved = new Stack<Vector2>();

        public static Vector2 Real => new Vector2(Futile.screen.pixelWidth, Futile.screen.pixelHeight);

        public static bool Widened => Futile.screen != null && (Futile.screen.pixelWidth != (int)Canvas.DesignWidth || Futile.screen.pixelHeight != (int)Canvas.DesignHeight);

        public static void Enter(Vector2 size)
        {
            int index = Custom.rainWorld.options.resolution;
            saved.Push(Options.screenResolutions[index]);
            Options.screenResolutions[index] = size;
        }

        public static void Exit()
        {
            Options.screenResolutions[Custom.rainWorld.options.resolution] = saved.Pop();
        }

        public static void Run(Vector2 size, Action action)
        {
            Enter(size);
            try
            {
                action();
            }
            finally
            {
                Exit();
            }
        }
    }

    public static class HudLayout
    {
        public static bool Centered = true;

        static bool Active => Centered && Futile.screen != null && Futile.screen.pixelWidth > (int)Canvas.DesignWidth;

        static Vector2 Size => new Vector2(Canvas.DesignWidth, Futile.screen.pixelHeight);

        static Vector2 Offset => new Vector2((Futile.screen.pixelWidth - Canvas.DesignWidth) / 2f, 0f);

        public static void Install()
        {
            On.HUD.HUD.ctor += HUD_ctor;
            On.HUD.HUD.Update += (orig, self) => Scoped(() => orig(self));
            On.HUD.HUD.Draw += HUD_Draw;
            On.HUD.HUD.InitSinglePlayerHud += (orig, self, cam) => Scoped(() => orig(self, cam));
            On.HUD.HUD.InitSafariHud += (orig, self, cam) => Scoped(() => orig(self, cam));
            On.HUD.HUD.InitMultiplayerHud += (orig, self, session) => Scoped(() => orig(self, session));
            On.HUD.HUD.InitGameOverMode += (orig, self, grasp, food, room, pos) => Scoped(() => orig(self, grasp, food, room, pos));
            On.HUD.HUD.ResetMap += (orig, self, data) => Scoped(() => orig(self, data));
            On.HUD.HUD.InitDialogBox += (orig, self) => Scoped(() => orig(self));
            On.HUD.HUD.InitChatLog += (orig, self, messages) => Scoped(() => orig(self, messages));
            On.HUD.TextPrompt.ctor += TextPrompt_ctor;
            On.HUD.Map.ctor += (orig, self, hud, data) => FullScreen(() => orig(self, hud, data));
            On.HUD.Map.Update += (orig, self) => FullScreen(() => orig(self));
            On.HUD.Map.Draw += (orig, self, t) => FullScreen(() => orig(self, t));
            On.JollyCoop.JollyHUD.JollyPlayerSpecificHud.ctor += (orig, self, hud, container, player) => FullScreen(() => orig(self, hud, container, player));
            On.JollyCoop.JollyHUD.JollyPlayerSpecificHud.Update += (orig, self) => FullScreen(() => orig(self));
            On.JollyCoop.JollyHUD.JollyPlayerSpecificHud.Draw += (orig, self, t) => FullScreen(() => orig(self, t));
        }

        static T Scoped<T>(Func<T> call)
        {
            if (!Active)
                return call();
            VirtualScreen.Enter(Size);
            try
            {
                return call();
            }
            finally
            {
                VirtualScreen.Exit();
            }
        }

        static void Scoped(Action call) => Scoped(() => { call(); return 0; });

        static void FullScreen(Action call)
        {
            if (Active)
                VirtualScreen.Run(VirtualScreen.Real, call);
            else
                call();
        }

        static void HUD_ctor(On.HUD.HUD.orig_ctor orig, HUD.HUD self, FContainer[] containers, RainWorld rainWorld, HUD.IOwnAHUD owner)
        {
            if (Active)
            {
                var own = (FContainer[])containers.Clone();
                for (int i = 1; i < containers.Length; i++)
                {
                    own[i] = new FContainer();
                    containers[i].AddChild(own[i]);
                }
                containers = own;
            }
            Scoped(() => orig(self, containers, rainWorld, owner));
        }

        static void TextPrompt_ctor(On.HUD.TextPrompt.orig_ctor orig, HUD.TextPrompt self, HUD.HUD hud)
        {
            orig(self, hud);
            if (!VirtualScreen.Widened)
                return;
            Vector2 real = VirtualScreen.Real;
            foreach (FSprite bar in self.sprites)
                bar.scaleX = real.x + 40f;
            self.fullscreenFade.scaleX = (real.x + 40f) / 16f;
            self.fullscreenFade.scaleY = (real.y + 40f) / 16f;
        }

        static void HUD_Draw(On.HUD.HUD.orig_Draw orig, HUD.HUD self, float timeStacker)
        {
            Scoped(() => orig(self, timeStacker));
            if (!Active)
                return;
            for (int i = 1; i < self.fContainers.Length; i++)
                self.fContainers[i]?.SetPosition(Offset);
        }
    }

    public static class InGameMenuLayout
    {
        static Vector2 Offset => (VirtualScreen.Real - Canvas.Design) / 2f;

        public static void Install()
        {
            On.Menu.PauseMenu.ctor += (orig, self, manager, game) => Scoped(() => orig(self, manager, game), self);
            On.Menu.PauseMenu.Update += (orig, self) => Scoped(() => orig(self), null);
            On.Menu.PauseMenu.GrafUpdate += (orig, self, t) => Scoped(() => orig(self, t), self);
            On.Menu.TutorialControlsPage.ctor += TutorialControlsPage_ctor;
            On.Menu.TutorialControlsPage.Update += (orig, self) => Scoped(() => orig(self), null);
            On.Menu.TutorialControlsPage.GrafUpdate += (orig, self, t) => Scoped(() => orig(self, t), self);
        }

        static void TutorialControlsPage_ctor(On.Menu.TutorialControlsPage.orig_ctor orig, TutorialControlsPage self, ProcessManager manager, RainWorldGame game, TutorialControlsPageOwner owner, FContainer hudContainer)
        {
            Scoped(() => orig(self, manager, game, owner, hudContainer), self);
            Cover(self.blackSprite);
        }

        static void Scoped(Action call, Menu.Menu? menu)
        {
            if (!VirtualScreen.Widened)
            {
                call();
                return;
            }
            VirtualScreen.Run(Canvas.Design, call);
            if (menu == null)
                return;
            if (menu is PauseMenu pause)
                Cover(pause.blackSprite);
            foreach (Page page in menu.pages)
                if (page.Container != null)
                    page.Container.SetPosition(Offset - (page.Container.container?.GetPosition() ?? Vector2.zero));
        }

        static void Cover(FSprite? sprite)
        {
            if (sprite == null || !VirtualScreen.Widened)
                return;
            sprite.scaleX = VirtualScreen.Real.x + 40f;
            sprite.scaleY = VirtualScreen.Real.y + 40f;
        }
    }
}
