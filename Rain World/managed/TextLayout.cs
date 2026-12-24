using System.Collections.Generic;
using System.Linq;
using System.Runtime.CompilerServices;
using HUD;
using MoreSlugcats;
using UnityEngine;

namespace RainWorldARFix
{
    public static class TextLayout
    {
        public static float Scale = 1f;

        static readonly ConditionalWeakTable<HudPart, FContainer> groups = new ConditionalWeakTable<HudPart, FContainer>();

        public static void Install()
        {
            if (Scale == 1f)
                return;
            On.HUD.DialogBox.InitiateSprites += (orig, self) =>
            {
                orig(self);
                Group(self, self.sprites.Append<FNode>(self.label));
            };
            On.HUD.DialogBox.Draw += (orig, self, t) =>
            {
                orig(self, t);
                if (self.CurrentMessage != null)
                    Place(self, new Vector2(self.DrawPos(t).x, 0f));
            };
            On.HUD.TextPrompt.ctor += (orig, self, hud) =>
            {
                orig(self, hud);
                Group(self, new FNode[] { self.label });
            };
            On.HUD.TextPrompt.Draw += (orig, self, t) =>
            {
                orig(self, t);
                if (self.musicSprite != null && groups.TryGetValue(self, out FContainer group) && self.musicSprite.container != group)
                    group.AddChild(self.musicSprite);
                Place(self, new Vector2(self.label.x, 0f));
            };
            On.MoreSlugcats.ChatLogDisplay.InitiateSprites += (orig, self) =>
            {
                orig(self);
                Group(self, self.sprites.Concat<FNode>(self.label));
            };
            On.MoreSlugcats.ChatLogDisplay.Draw += (orig, self, t) =>
            {
                orig(self, t);
                Place(self, Screen(self.hud) / 2f);
            };
            On.HUD.HUD.ClearAllSprites += (orig, self) =>
            {
                orig(self);
                foreach (HudPart part in self.parts)
                    if (groups.TryGetValue(part, out FContainer group))
                        group.RemoveFromContainer();
            };
        }

        static Vector2 Screen(HUD.HUD hud) => hud.rainWorld.options.ScreenSize;

        static void Group(HudPart part, IEnumerable<FNode> nodes)
        {
            var group = new FContainer();
            part.hud.fContainers[1].AddChild(group);
            foreach (FNode node in nodes)
                if (node != null)
                    group.AddChild(node);
            group.scale = Scale;
            groups.Remove(part);
            groups.Add(part, group);
        }

        static void Place(HudPart part, Vector2 pivot)
        {
            if (groups.TryGetValue(part, out FContainer group))
                group.SetPosition(pivot * (1f - Scale));
        }
    }
}
