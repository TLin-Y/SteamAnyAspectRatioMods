using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Reflection.Emit;
using System.Threading;
using HarmonyLib;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;
using Celeste;

namespace CelesteARFix
{
    public static class Entry
    {
        public static string Dir { get; private set; }
        static readonly object logLock = new object();

        public static void Log(string s)
        {
            lock (logLock)
                File.AppendAllText(Path.Combine(Dir, "Celeste_ARFix.log"), DateTime.Now.ToString("HH:mm:ss.fff ") + s + Environment.NewLine);
        }

        public static int Start(string dir)
        {
            Dir = dir;
            File.WriteAllText(Path.Combine(dir, "Celeste_ARFix.log"), "");
            AppDomain.CurrentDomain.AssemblyResolve += (o, e) =>
            {
                var f = Path.Combine(dir, new AssemblyName(e.Name).Name + ".dll");
                return File.Exists(f) ? Assembly.LoadFrom(f) : null;
            };
            var loaded = typeof(GameLoader).GetField("loaded", BindingFlags.Instance | BindingFlags.NonPublic);
            int result = -1;
            Action installOnGameThread = () =>
            {
                if (result != -1) return;
                try
                {
                    result = Fix.Install();
                }
                catch (Exception e)
                {
                    result = 0;
                    Log(e.ToString());
                }
            };
            for (int i = 0; i < 600 && result == -1; i++)
            {
                if (Engine.Instance == null) { Thread.Sleep(500); continue; }
                var scene = Engine.Scene;
                var loader = scene as GameLoader;
                if (scene != null && (loader == null || loaded == null || (bool)loaded.GetValue(loader)))
                    scene.OnEndOfFrame += installOnGameThread;
                Thread.Sleep(500);
            }
            if (result == -1) Log("game did not finish loading: mod not installed");
            return result == 1 ? 1 : 0;
        }
    }

    public static class Ini
    {
        static readonly Dictionary<string, string> values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);

        public static void Load(string path)
        {
            if (!File.Exists(path)) return;
            string section = "";
            foreach (var raw in File.ReadAllLines(path))
            {
                var line = raw.Trim();
                if (line.Length == 0 || line[0] == ';' || line[0] == '#') continue;
                if (line[0] == '[') { section = line.Trim('[', ']').Trim(); continue; }
                int eq = line.IndexOf('=');
                if (eq > 0) values[section + "." + line.Substring(0, eq).Trim()] = line.Substring(eq + 1).Trim();
            }
        }

        static string Str(string s, string k) { string v; return values.TryGetValue(s + "." + k, out v) ? v : null; }
        public static int Int(string s, string k, int d) { int v; return int.TryParse(Str(s, k), out v) ? v : d; }
        public static bool Bool(string s, string k, bool d) { var v = Str(s, k); return v == null ? d : v.Equals("true", StringComparison.OrdinalIgnoreCase) || v == "1"; }
    }

    public static class BlendFix
    {
        public static void Install()
        {
            var gameMax = LightingRenderer.GradientBlendState.ColorBlendFunction;
            if (!UsesMinMax(gameMax)) { Entry.Log("blend check: lighting blend not recognised, blend states stay stock"); return; }
            var measured = MeasureBlend(gameMax);
            if (measured == null) return;
            bool swapped = measured.Value.R < 150;
            Entry.Log("blend check: the game's Max gave " + measured.Value.R + "," + measured.Value.G + (swapped ? " (Min and Max swapped by the graphics layer, fixing)" : " (ok)"));
            if (!swapped) return;
            foreach (var field in typeof(LightingRenderer).Assembly.GetTypes().SelectMany(t => t.GetFields(BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic)))
            {
                if (field.FieldType != typeof(BlendState) || field.DeclaringType.IsGenericTypeDefinition) continue;
                var state = field.GetValue(null) as BlendState;
                if (state == null || !(UsesMinMax(state.ColorBlendFunction) || UsesMinMax(state.AlphaBlendFunction))) continue;
                state.ColorBlendFunction = Swap(state.ColorBlendFunction);
                state.AlphaBlendFunction = Swap(state.AlphaBlendFunction);
                Entry.Log("blend fixed: " + field.DeclaringType.Name + "." + field.Name);
            }
        }

        static bool UsesMinMax(BlendFunction f)
        {
            return f == BlendFunction.Min || f == BlendFunction.Max;
        }

        static BlendFunction Swap(BlendFunction f)
        {
            return f == BlendFunction.Min ? BlendFunction.Max : f == BlendFunction.Max ? BlendFunction.Min : f;
        }

        static Color? MeasureBlend(BlendFunction function)
        {
            var device = Engine.Graphics.GraphicsDevice;
            var previous = device.GetRenderTargets();
            var test = new BlendState
            {
                ColorSourceBlend = Blend.One,
                ColorDestinationBlend = Blend.One,
                ColorBlendFunction = function,
                AlphaSourceBlend = Blend.One,
                AlphaDestinationBlend = Blend.One,
                AlphaBlendFunction = function
            };
            using (var target = new RenderTarget2D(device, 1, 1))
            using (var white = new Texture2D(device, 1, 1))
            using (var batch = new SpriteBatch(device))
            {
                white.SetData(new[] { Color.White });
                device.SetRenderTarget(target);
                device.Clear(new Color(100, 100, 100, 100));
                batch.Begin(SpriteSortMode.Immediate, test, SamplerState.PointClamp, DepthStencilState.None, RasterizerState.CullNone);
                batch.Draw(white, Vector2.Zero, new Color(200, 50, 200, 50));
                batch.End();
                device.SetRenderTargets(previous);
                var result = new Color[1];
                target.GetData(result);
                if (result[0].R == 100 && result[0].G == 100)
                {
                    Entry.Log("blend check: test draw had no effect, blend states stay stock");
                    return null;
                }
                return result[0];
            }
        }
    }

    public static class Fix
    {
        public static int CanvasW = 320, CanvasH = 180;
        public static int MarginX, MarginY;
        public static int ScreenW = 1920, ScreenH = 1080;
        public static Matrix FitMatrix = Matrix.Identity;
        public static Rectangle FitRect;
        static int IniW, IniH;
        static bool FillsScreen { get { return IniW <= 0 || IniH <= 0; } }
        static bool ForcesSize { get { return !FillsScreen && IniW != UseGameSize; } }
        const int UseGameSize = 1;
        static int buffersW = 320, buffersH = 180;
        static bool viewApplied, wipeFit, inHud;
        static Harmony harmony;

        public static int Install()
        {
            try { BlendFix.Install(); }
            catch (Exception e) { Entry.Log("blend check failed, blend states stay stock: " + e); }
            Ini.Load(Path.Combine(Entry.Dir, "Celeste_ARFix.ini"));
            if (!Ini.Bool("AspectRatio", "Enabled", true))
            {
                Entry.Log("disabled in INI");
                return 1;
            }
            IniW = Ini.Int("Resolution", "Width", 0);
            IniH = Ini.Int("Resolution", "Height", 0);
            harmony = new Harmony("celeste.arfix");
            Transpile(typeof(Level), "Render", "CompositeTranspiler");
            Consts(AccessTools.Method(typeof(GameplayBuffers), "Create"), true);
            if (compositeScale != 1 || compositeDraw != 1 || bufferSites != 14)
            {
                harmony.UnpatchAll(harmony.Id);
                Entry.Log("game code not recognised (composite " + compositeScale + "/" + compositeDraw + ", buffers " + bufferSites + "): mod disabled, game runs unchanged");
                return 1;
            }
            Pre(typeof(Engine), "SetWindowed", "BeforeSetWindowed");
            Post(typeof(Engine), "UpdateView", "AfterUpdateView");
            Pre(typeof(Level), "BeforeRender", "BeforeLevelRender");
            Post(typeof(Level), "AfterRender", "AfterLevelRender");
            foreach (var t in typeof(Backdrop).Assembly.GetTypes().Where(t => t.IsSubclassOf(typeof(Backdrop))))
                foreach (var m in t.GetMethods(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly).Cast<MethodBase>().Concat(t.GetConstructors(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic)))
                    if (m.Name == "Render" || m.Name == "Update" || m.Name == "BeforeRender" || m.Name == ".ctor")
                        Consts(m, false);
            Consts(AccessTools.Method(typeof(LightingRenderer), "BeforeRender"), false);
            Transpile(typeof(Parallax), "Render", "ParallaxTranspiler");
            Mountain();
            Wipes();
            ScreenRects();
            Transpile(typeof(HiresSnow), "Render", "HiresSnowRenderTranspiler");
            Transpile(typeof(HiresSnow), "Reset", "HiresSnowSizeTranspiler");
            Transpile(typeof(HiresSnow), "Update", "HiresSnowSizeTranspiler");
            Transpile(AccessTools.Inner(typeof(HiresSnow), "Particle"), "Reset", "HiresSnowSizeTranspiler");
            Transpile(typeof(HiresRenderer), "BeginRender", "HudBeginTranspiler");
            harmony.Patch(AccessTools.Method(typeof(HiresRenderer), "BeforeRender"), prefix: Hook("HudOn"), postfix: Hook("HudOff"));
            harmony.Patch(AccessTools.Method(typeof(HiresRenderer), "Render"), prefix: Hook("HudOn"), postfix: Hook("HudRenderDone"));
            Transpile(typeof(MountainRenderer), "Render", "CoverTextureTranspiler");
            Pre(typeof(Engine), "Update", "EnsureView");
            Entry.Log("installed");
            return 1;
        }

        static HarmonyMethod Hook(string name)
        {
            return new HarmonyMethod(typeof(Fix), name);
        }

        static MethodInfo Call(string name)
        {
            return AccessTools.Method(typeof(Fix), name);
        }

        static void Swap(CodeInstruction ci, string name)
        {
            ci.opcode = OpCodes.Call;
            ci.operand = Call(name);
        }

        static void Pre(Type t, string name, string hook)
        {
            harmony.Patch(AccessTools.Method(t, name), prefix: Hook(hook));
        }

        static void Post(Type t, string name, string hook)
        {
            harmony.Patch(AccessTools.Method(t, name), postfix: Hook(hook));
        }

        static void Transpile(Type t, string name, string transpiler)
        {
            harmony.Patch(AccessTools.Method(t, name), transpiler: Hook(transpiler));
        }

        public static void BeforeSetWindowed(ref int width, ref int height)
        {
            if (ForcesSize)
            {
                width = IniW;
                height = IniH;
            }
        }

        static readonly MethodInfo updateView = AccessTools.Method(typeof(Engine), "UpdateView");
        static readonly PropertyInfo viewport = typeof(Engine).GetProperty("Viewport", BindingFlags.Static | BindingFlags.Public);

        public static void EnsureView()
        {
            if (viewApplied) return;
            viewApplied = true;
            if (ForcesSize)
                Engine.SetWindowed(IniW, IniH);
            else if (FillsScreen && !Engine.Graphics.IsFullScreen)
                Engine.SetFullscreen();
            updateView.Invoke(Engine.Instance, null);
        }

        public static void AfterUpdateView()
        {
            var pp = Engine.Graphics.GraphicsDevice.PresentationParameters;
            ScreenW = pp.BackBufferWidth;
            ScreenH = pp.BackBufferHeight;
            var vp = Engine.Viewport;
            FitRect = new Rectangle(vp.X, vp.Y, vp.Width, vp.Height);
            FitMatrix = Engine.ScreenMatrix * Matrix.CreateTranslation(vp.X, vp.Y, 0f);
            Engine.ScreenMatrix = FitMatrix;
            viewport.SetValue(null, new Viewport { X = 0, Y = 0, Width = ScreenW, Height = ScreenH, MinDepth = 0f, MaxDepth = 1f }, null);
            float gamePixel = Engine.ViewWidth / 320f;
            CanvasW = Even((int)Math.Ceiling(ScreenW / gamePixel - 0.01f), 320);
            CanvasH = Even((int)Math.Ceiling(ScreenH / gamePixel - 0.01f), 180);
            MarginX = (CanvasW - 320) / 2;
            MarginY = (CanvasH - 180) / 2;
            Entry.Log("screen " + ScreenW + "x" + ScreenH + ", canvas " + CanvasW + "x" + CanvasH);
            if ((CanvasW != buffersW || CanvasH != buffersH) && GameplayBuffers.Gameplay != null)
                GameplayBuffers.Create();
        }

        static int Even(int v, int min)
        {
            v = Math.Max(v, min);
            return v + (v & 1);
        }

        public static void BeforeLevelRender(Level __instance)
        {
            if (buffersW != CanvasW || buffersH != CanvasH) GameplayBuffers.Create();
            var cam = __instance.Camera;
            cam.Position -= new Vector2(MarginX, MarginY);
            cam.Viewport.Width = CanvasW;
            cam.Viewport.Height = CanvasH;
        }

        public static void AfterLevelRender(Level __instance)
        {
            var cam = __instance.Camera;
            cam.Position += new Vector2(MarginX, MarginY);
            cam.Viewport.Width = 320;
            cam.Viewport.Height = 180;
        }

        public static void BuffersCreated()
        {
            buffersW = CanvasW;
            buffersH = CanvasH;
        }

        public static float W() { return CanvasW; }
        public static float H() { return CanvasH; }
        public static float HalfW() { return CanvasW / 2; }
        public static float HalfH() { return CanvasH / 2; }
        public static float WPad64() { return CanvasW + 64; }
        public static float HPad64() { return CanvasH + 64; }
        public static float WPad32() { return CanvasW + 32; }
        public static float HPad32() { return CanvasH + 32; }
        public static float WPad2() { return CanvasW + 2; }
        public static float HPad2() { return CanvasH + 2; }
        public static int IW() { return CanvasW; }
        public static int IH() { return CanvasH; }
        public static int IHalfW() { return CanvasW / 2; }
        public static int IHalfH() { return CanvasH / 2; }
        public static int IWPad64() { return CanvasW + 64; }
        public static int IHPad64() { return CanvasH + 64; }
        public static int IWPad32() { return CanvasW + 32; }
        public static int IHPad32() { return CanvasH + 32; }

        static readonly Dictionary<int, string> floatConsts = new Dictionary<int, string>
        {
            { 320, "W" }, { 180, "H" }, { 160, "HalfW" }, { 90, "HalfH" }, { 384, "WPad64" }, { 244, "HPad64" },
            { 352, "WPad32" }, { 212, "HPad32" }, { 322, "WPad2" }, { 182, "HPad2" },
        };
        static readonly Dictionary<int, string> intConsts = new Dictionary<int, string>
        {
            { 320, "IW" }, { 180, "IH" }, { 160, "IHalfW" }, { 90, "IHalfH" }, { 384, "IWPad64" }, { 244, "IHPad64" },
            { 352, "IWPad32" }, { 212, "IHPad32" },
        };

        static int bufferSites;
        static bool sizeOnly;

        static void Consts(MethodBase m, bool buffers)
        {
            var body = m == null ? null : m.GetMethodBody();
            if (body == null || (!buffers && !HasConstTarget(body.GetILAsByteArray()))) return;
            sizeOnly = buffers;
            harmony.Patch(m, transpiler: Hook("ConstTranspiler"));
            if (buffers && bufferSites == 14) harmony.Patch(m, postfix: Hook("BuffersCreated"));
        }

        static IEnumerable<CodeInstruction> ConstTranspiler(IEnumerable<CodeInstruction> code)
        {
            int n = 0;
            var list = code.ToList();
            foreach (var ci in list)
            {
                int v;
                if (ci.opcode == OpCodes.Ldc_R4 && (float)ci.operand == Math.Floor((float)ci.operand)) v = (int)(float)ci.operand;
                else if (ci.opcode == OpCodes.Ldc_I4 || ci.opcode == OpCodes.Ldc_I4_S) v = Convert.ToInt32(ci.operand);
                else continue;
                if (sizeOnly && v != 320 && v != 180) continue;
                string target;
                if ((ci.opcode == OpCodes.Ldc_R4 ? floatConsts : intConsts).TryGetValue(v, out target))
                {
                    Swap(ci, target);
                    n++;
                }
            }
            if (sizeOnly) bufferSites = n;
            return list;
        }

        static int compositeScale, compositeDraw;

        public static Matrix LevelScale(float s)
        {
            return Matrix.CreateTranslation(-MarginX, -MarginY, 0f) * Matrix.CreateScale(s);
        }

        public static void DrawLevel(SpriteBatch sb, Texture2D tex, Vector2 pos, Rectangle? src, Color color, float rot, Vector2 origin, float scale, SpriteEffects fx, float depth)
        {
            var m = new Vector2(MarginX, MarginY);
            sb.Draw(tex, pos + m, src, color, rot, origin + m, scale, fx, depth);
        }

        static IEnumerable<CodeInstruction> CompositeTranspiler(IEnumerable<CodeInstruction> code)
        {
            var createScale = AccessTools.Method(typeof(Matrix), "CreateScale", new[] { typeof(float) });
            var draw = AccessTools.Method(typeof(SpriteBatch), "Draw", new[] { typeof(Texture2D), typeof(Vector2), typeof(Rectangle?), typeof(Color), typeof(float), typeof(Vector2), typeof(float), typeof(SpriteEffects), typeof(float) });
            var list = code.ToList();
            for (int i = 0; i < list.Count; i++)
            {
                var ci = list[i];
                if (ci.opcode == OpCodes.Ldc_R4 && (float)ci.operand == 6f && i + 1 < list.Count && list[i + 1].Calls(createScale))
                {
                    list[i + 1].operand = Call("LevelScale");
                    compositeScale++;
                }
                else if (ci.Calls(draw))
                {
                    Swap(ci, "DrawLevel");
                    compositeDraw++;
                }
                else if (ci.opcode == OpCodes.Ldc_R4 && ((float)ci.operand == 322f || (float)ci.operand == 182f))
                    Swap(ci, (float)ci.operand == 322f ? "WPad2" : "HPad2");
            }
            return list;
        }

        public static Vector2 ParallaxFloor(Vector2 pos, Vector2 scroll)
        {
            return new Vector2(pos.X + MarginX * (1f - scroll.X), pos.Y + MarginY * (1f - scroll.Y)).Floor();
        }

        static readonly Dictionary<MTexture, MTexture[]> parallaxEdges = new Dictionary<MTexture, MTexture[]>();

        public static void DrawParallax(MTexture tex, Vector2 pos, Vector2 origin, Color color, float scale, float rotation, SpriteEffects flip, Parallax layer)
        {
            tex.Draw(pos, origin, color, scale, rotation, flip);
            if (layer.LoopX && layer.LoopY) return;
            int w = tex.Width, h = tex.Height;
            if (tex.DrawOffset != Vector2.Zero || tex.ClipRect.Width != w || tex.ClipRect.Height != h) return;
            MTexture[] edge;
            if (!parallaxEdges.TryGetValue(tex, out edge))
                parallaxEdges[tex] = edge = new[] { tex.GetSubtexture(0, 0, w, 1), tex.GetSubtexture(0, h - 1, w, 1), tex.GetSubtexture(0, 0, 1, h), tex.GetSubtexture(w - 1, 0, 1, h) };
            bool flipX = (flip & SpriteEffects.FlipHorizontally) != 0, flipY = (flip & SpriteEffects.FlipVertically) != 0;
            if (!layer.LoopY)
            {
                float top = pos.Y, bottom = pos.Y + h;
                if (top > 0 && top <= MarginY) edge[flipY ? 1 : 0].Draw(new Vector2(pos.X, 0), Vector2.Zero, color, new Vector2(1, top), 0, flip);
                if (bottom < CanvasH && bottom >= MarginY + 180) edge[flipY ? 0 : 1].Draw(new Vector2(pos.X, bottom), Vector2.Zero, color, new Vector2(1, CanvasH - bottom), 0, flip);
            }
            if (!layer.LoopX)
            {
                float left = pos.X, right = pos.X + w;
                if (left > 0 && left <= MarginX) edge[flipX ? 3 : 2].Draw(new Vector2(0, pos.Y), Vector2.Zero, color, new Vector2(left, 1), 0, flip);
                if (right < CanvasW && right >= MarginX + 320) edge[flipX ? 2 : 3].Draw(new Vector2(right, pos.Y), Vector2.Zero, color, new Vector2(CanvasW - right, 1), 0, flip);
            }
        }

        static IEnumerable<CodeInstruction> ParallaxTranspiler(IEnumerable<CodeInstruction> code)
        {
            var subtract = AccessTools.Method(typeof(Vector2), "op_Subtraction", new[] { typeof(Vector2), typeof(Vector2) });
            var floor = AccessTools.Method(typeof(Calc), "Floor", new[] { typeof(Vector2) });
            var draw = AccessTools.Method(typeof(MTexture), "Draw", new[] { typeof(Vector2), typeof(Vector2), typeof(Color), typeof(float), typeof(float), typeof(SpriteEffects) });
            bool afterSubtract = false, done = false;
            foreach (var ci in code)
            {
                if (ci.Calls(draw))
                {
                    yield return new CodeInstruction(OpCodes.Ldarg_0);
                    Swap(ci, "DrawParallax");
                }
                if (afterSubtract && !done && ci.Calls(floor))
                {
                    yield return new CodeInstruction(OpCodes.Ldarg_0);
                    yield return new CodeInstruction(OpCodes.Ldfld, AccessTools.Field(typeof(Backdrop), "Scroll"));
                    ci.operand = Call("ParallaxFloor");
                    done = true;
                }
                afterSubtract = ci.Calls(subtract);
                yield return ci;
            }
        }

        static readonly AccessTools.FieldRef<MountainModel, Ring> fogRef = AccessTools.FieldRefAccess<MountainModel, Ring>("fog");
        static readonly AccessTools.FieldRef<MountainModel, Ring> fog2Ref = AccessTools.FieldRefAccess<MountainModel, Ring>("fog2");
        static Ring fog, fog2;

        public static int MountainW() { return ScreenW; }
        public static int MountainH() { return ScreenH; }
        public static int MountainBufferW() { return Math.Min(4096, (int)Math.Ceiling(ScreenW * MountainBufferScale())); }
        public static int MountainBufferH() { return Math.Min(4096, (int)Math.Ceiling(ScreenH * MountainBufferScale())); }

        static float MountainBufferScale()
        {
            return Math.Min(Math.Min(1f, 1920f / Math.Max(1, Engine.ViewWidth)), Math.Min(4096f / ScreenW, 4096f / ScreenH));
        }

        public static Matrix MountainPerspective(float fov, float aspect, float near, float far)
        {
            float screenAspect = ScreenW / (float)ScreenH;
            float stockAspect = 16f / 9f;
            if (screenAspect < stockAspect)
                fov = 2f * (float)Math.Atan(Math.Tan(fov / 2f) * stockAspect / screenAspect);
            return Matrix.CreatePerspectiveFieldOfView(fov, screenAspect, near, far);
        }

        public static void BeforeMountain(MountainModel __instance)
        {
            fog = fogRef(__instance);
            fog2 = fog2Ref(__instance);
        }

        public static void BeforeRingDraw(Ring __instance, ref Matrix matrix)
        {
            if (__instance != fog && __instance != fog2) return;
            float widen = ScreenW / (float)ScreenH / (16f / 9f);
            if (widen > 1f) matrix = Matrix.CreateScale(widen, 1f, widen) * matrix;
        }

        static void Mountain()
        {
            foreach (var name in new[] { "ResetRenderTargets", "Render", "BeforeRender" })
                Transpile(typeof(MountainModel), name, "MountainTranspiler");
            Pre(typeof(Ring), "Draw", "BeforeRingDraw");
            Pre(typeof(MountainModel), "BeforeRender", "BeforeMountain");
        }

        static IEnumerable<CodeInstruction> MountainTranspiler(IEnumerable<CodeInstruction> code)
        {
            var viewW = AccessTools.PropertyGetter(typeof(Engine), "ViewWidth");
            var viewH = AccessTools.PropertyGetter(typeof(Engine), "ViewHeight");
            var perspective = AccessTools.Method(typeof(Matrix), "CreatePerspectiveFieldOfView", new[] { typeof(float), typeof(float), typeof(float), typeof(float) });
            foreach (var ci in code)
            {
                if (ci.Calls(viewW)) ci.operand = Call("MountainW");
                else if (ci.Calls(viewH)) ci.operand = Call("MountainH");
                else if (ci.Calls(perspective)) ci.operand = Call("MountainPerspective");
                else if (ci.opcode == OpCodes.Ldc_I4 && (int)ci.operand == 1920) Swap(ci, "MountainBufferW");
                else if (ci.opcode == OpCodes.Ldc_I4 && (int)ci.operand == 1080) Swap(ci, "MountainBufferH");
                yield return ci;
            }
        }

        public static Matrix WipeMatrix(float s)
        {
            if (wipeFit) return FitMatrix;
            float cover = Math.Max(ScreenW / 1920f, ScreenH / 1080f);
            return Matrix.CreateScale(cover) * Matrix.CreateTranslation((ScreenW - 1920f * cover) / 2f, (ScreenH - 1080f * cover) / 2f, 0f);
        }

        public static void FitOn() { wipeFit = true; }
        public static void FitOff() { wipeFit = false; }

        static void Wipes()
        {
            Transpile(typeof(ScreenWipe), "DrawPrimitives", "WipeTranspiler");
            foreach (var t in new[] { typeof(SpotlightWipe), typeof(KeyDoorWipe), typeof(HeartWipe) })
                harmony.Patch(AccessTools.Method(t, "Render"), prefix: Hook("FitOn"), postfix: Hook("FitOff"));
        }

        static IEnumerable<CodeInstruction> WipeTranspiler(IEnumerable<CodeInstruction> code)
        {
            var createScale = AccessTools.Method(typeof(Matrix), "CreateScale", new[] { typeof(float) });
            foreach (var ci in code)
            {
                if (ci.Calls(createScale)) ci.operand = Call("WipeMatrix");
                yield return ci;
            }
        }

        public static float CoverX(float x) { return x - FitMatrix.Translation.X / FitMatrix.M11; }
        public static float CoverY(float y) { return y - FitMatrix.Translation.Y / FitMatrix.M22; }
        public static float CoverW(float w) { return w - 1920f + ScreenW / FitMatrix.M11; }
        public static float CoverH(float h) { return h - 1080f + ScreenH / FitMatrix.M22; }
        public static Matrix HudCoverMatrix() { return Matrix.CreateTranslation(CoverX(0f), CoverY(0f), 0f) * FitMatrix; }
        public static int HudCoverW() { return (int)Math.Ceiling(CoverW(1920f)); }
        public static int HudCoverH() { return (int)Math.Ceiling(CoverH(1080f)); }

        static IEnumerable<CodeInstruction> HiresSnowRenderTranspiler(IEnumerable<CodeInstruction> code)
        {
            var screenMatrix = AccessTools.Field(typeof(Engine), "ScreenMatrix");
            foreach (var ci in code)
            {
                if (ci.LoadsField(screenMatrix)) Swap(ci, "HudCoverMatrix");
                else if (ci.opcode == OpCodes.Ldc_I4 && (int)ci.operand == 1920) Swap(ci, "HudCoverW");
                else if (ci.opcode == OpCodes.Ldc_I4 && (int)ci.operand == 1080) Swap(ci, "HudCoverH");
                yield return ci;
            }
        }

        static IEnumerable<CodeInstruction> HiresSnowSizeTranspiler(IEnumerable<CodeInstruction> code)
        {
            var width = AccessTools.PropertyGetter(typeof(Engine), "Width");
            var height = AccessTools.PropertyGetter(typeof(Engine), "Height");
            foreach (var ci in code)
            {
                if (ci.Calls(width)) ci.operand = Call("HudCoverW");
                else if (ci.Calls(height)) ci.operand = Call("HudCoverH");
                yield return ci;
            }
        }

        static readonly List<Color> hudFades = new List<Color>();
        static readonly RasterizerState scissor = new RasterizerState { CullMode = CullMode.None, ScissorTestEnable = true };

        public static void HudOn() { inHud = true; }
        public static void HudOff() { inHud = false; }

        public static RasterizerState HudRasterizer()
        {
            if (HiresRenderer.DrawToBuffer || (FitRect.Width >= ScreenW && FitRect.Height >= ScreenH)) return RasterizerState.CullNone;
            Engine.Graphics.GraphicsDevice.ScissorRectangle = FitRect;
            return scissor;
        }

        static IEnumerable<CodeInstruction> HudBeginTranspiler(IEnumerable<CodeInstruction> code)
        {
            var cullNone = AccessTools.Field(typeof(RasterizerState), "CullNone");
            foreach (var ci in code)
            {
                if (ci.LoadsField(cullNone)) Swap(ci, "HudRasterizer");
                yield return ci;
            }
        }

        public static void DrawCoverRect(float x, float y, float w, float h, Color color)
        {
            Draw.Rect(x, y, w, h, color);
            if (inHud && color.A > 0) hudFades.Add(color);
        }

        public static void HudRenderDone()
        {
            inHud = false;
            if (hudFades.Count == 0) return;
            if (FitRect.Width < ScreenW || FitRect.Height < ScreenH)
            {
                float l = CoverX(0f), t = CoverY(0f), r = CoverW(1920f) + l, b = CoverH(1080f) + t;
                Draw.SpriteBatch.Begin(SpriteSortMode.Deferred, BlendState.AlphaBlend, SamplerState.LinearClamp, DepthStencilState.None, RasterizerState.CullNone, null, Engine.ScreenMatrix);
                foreach (var c in hudFades)
                {
                    if (l < 0f) Draw.Rect(l - 1f, t - 1f, -l + 1f, b - t + 2f, c);
                    if (r > 1920f) Draw.Rect(1920f, t - 1f, r - 1920f + 1f, b - t + 2f, c);
                    if (t < 0f) Draw.Rect(0f, t - 1f, 1920f, -t + 1f, c);
                    if (b > 1080f) Draw.Rect(0f, 1080f, 1920f, b - 1080f + 1f, c);
                }
                Draw.SpriteBatch.End();
            }
            hudFades.Clear();
        }

        public static void DrawCoverTexture(MTexture tex, Vector2 pos, Vector2 origin, Color color)
        {
            if (tex.Width >= 1900 && tex.Height >= 1060)
                tex.Draw(new Vector2(CoverX(pos.X), CoverY(pos.Y)), origin, color, new Vector2(CoverW(1920f) / tex.Width, CoverH(1080f) / tex.Height));
            else
                tex.Draw(pos, origin, color);
        }

        static IEnumerable<CodeInstruction> CoverTextureTranspiler(IEnumerable<CodeInstruction> code)
        {
            var draw = AccessTools.Method(typeof(MTexture), "Draw", new[] { typeof(Vector2), typeof(Vector2), typeof(Color) });
            foreach (var ci in code)
            {
                if (ci.Calls(draw)) Swap(ci, "DrawCoverTexture");
                yield return ci;
            }
        }

        public static float CanvasRectW(float w) { return w - 320f + CanvasW; }
        public static float CanvasRectH(float h) { return h - 180f + CanvasH; }

        static readonly float[] coverRectWidths = { 1920f, 1922f, 1940f, 2120f };
        static readonly float[][] canvasRectSizes = { new[] { 320f, 180f }, new[] { 322f, 182f }, new[] { 340f, 200f }, new[] { 370f, 190f } };

        static void ScreenRects()
        {
            var rectCall = BitConverter.GetBytes(AccessTools.Method(typeof(Draw), "Rect", new[] { typeof(float), typeof(float), typeof(float), typeof(float), typeof(Color) }).MetadataToken);
            foreach (var t in typeof(Level).Assembly.GetTypes().Where(t => t.Namespace != "Celeste.Editor"))
                foreach (var m in t.GetMethods(BindingFlags.Instance | BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly))
                {
                    if (m.IsAbstract || m.ContainsGenericParameters) continue;
                    MethodBody body;
                    try { body = m.GetMethodBody(); } catch { continue; }
                    if (body == null) continue;
                    var il = body.GetILAsByteArray();
                    bool cover = HasCoverRect(il);
                    bool canvas = HasCanvasSize(il) && HasCall(il, rectCall);
                    if (!cover && !canvas) continue;
                    var processor = harmony.CreateProcessor(m);
                    if (cover) processor.AddTranspiler(Hook("CoverRectTranspiler"));
                    if (canvas) processor.AddTranspiler(Hook("CanvasRectTranspiler"));
                    processor.Patch();
                }
        }

        static bool HasCoverRect(byte[] il)
        {
            for (int i = 0; i + 19 < il.Length; i++)
            {
                if (il[i] != 0x22 || il[i + 5] != 0x22 || il[i + 10] != 0x22 || il[i + 15] != 0x22) continue;
                float x = BitConverter.ToSingle(il, i + 1), y = BitConverter.ToSingle(il, i + 6), w = BitConverter.ToSingle(il, i + 11), h = BitConverter.ToSingle(il, i + 16);
                if (x == y && coverRectWidths.Contains(w) && w - 1920f == -2f * x && h - 1080f == -2f * y) return true;
            }
            return false;
        }

        static bool HasCanvasSize(byte[] il)
        {
            for (int i = 0; i + 9 < il.Length; i++)
            {
                if (il[i] != 0x22 || il[i + 5] != 0x22) continue;
                float w = BitConverter.ToSingle(il, i + 1), h = BitConverter.ToSingle(il, i + 6);
                if (canvasRectSizes.Any(sz => sz[0] == w && sz[1] == h)) return true;
            }
            return false;
        }

        static bool HasCall(byte[] il, byte[] token)
        {
            for (int i = 0; i + 4 < il.Length; i++)
                if ((il[i] == 0x28 || il[i] == 0x6F) && il[i + 1] == token[0] && il[i + 2] == token[1] && il[i + 3] == token[2] && il[i + 4] == token[3]) return true;
            return false;
        }

        static bool HasConstTarget(byte[] il)
        {
            for (int i = 0; i + 1 < il.Length; i++)
            {
                if (il[i] == 0x1F && intConsts.ContainsKey((sbyte)il[i + 1])) return true;
                if (i + 4 >= il.Length) continue;
                if (il[i] == 0x20 && intConsts.ContainsKey(BitConverter.ToInt32(il, i + 1))) return true;
                if (il[i] == 0x22)
                {
                    float f = BitConverter.ToSingle(il, i + 1);
                    if (f == Math.Floor(f) && Math.Abs(f) < int.MaxValue && floatConsts.ContainsKey((int)f)) return true;
                }
            }
            return false;
        }

        static IEnumerable<CodeInstruction> CoverRectTranspiler(IEnumerable<CodeInstruction> code)
        {
            var rect = AccessTools.Method(typeof(Draw), "Rect", new[] { typeof(float), typeof(float), typeof(float), typeof(float), typeof(Color) });
            var list = code.ToList();
            for (int i = 0; i + 3 < list.Count; i++)
            {
                if (list[i].opcode != OpCodes.Ldc_R4 || list[i + 1].opcode != OpCodes.Ldc_R4 || list[i + 2].opcode != OpCodes.Ldc_R4 || list[i + 3].opcode != OpCodes.Ldc_R4) continue;
                float x = (float)list[i].operand, y = (float)list[i + 1].operand, w = (float)list[i + 2].operand, h = (float)list[i + 3].operand;
                if (x != y || !coverRectWidths.Contains(w) || w - 1920f != -2f * x || h - 1080f != -2f * y) continue;
                for (int j = i + 4; j < list.Count; j++)
                    if (list[j].Calls(rect)) { list[j].operand = Call("DrawCoverRect"); break; }
                list.Insert(i + 4, new CodeInstruction(OpCodes.Call, Call("CoverH")));
                list.Insert(i + 3, new CodeInstruction(OpCodes.Call, Call("CoverW")));
                list.Insert(i + 2, new CodeInstruction(OpCodes.Call, Call("CoverY")));
                list.Insert(i + 1, new CodeInstruction(OpCodes.Call, Call("CoverX")));
                i += 7;
            }
            return list;
        }

        static IEnumerable<CodeInstruction> CanvasRectTranspiler(IEnumerable<CodeInstruction> code)
        {
            var rect = AccessTools.Method(typeof(Draw), "Rect", new[] { typeof(float), typeof(float), typeof(float), typeof(float), typeof(Color) });
            var coverRect = Call("DrawCoverRect");
            var list = code.ToList();
            for (int j = 0; j < list.Count; j++)
            {
                if (!list[j].Calls(rect) && !list[j].Calls(coverRect)) continue;
                for (int i = j - 2; i >= Math.Max(0, j - 14); i--)
                {
                    if (list[i].opcode != OpCodes.Ldc_R4 || list[i + 1].opcode != OpCodes.Ldc_R4) continue;
                    float w = (float)list[i].operand, h = (float)list[i + 1].operand;
                    if (!canvasRectSizes.Any(sz => sz[0] == w && sz[1] == h)) break;
                    list.Insert(i + 2, new CodeInstruction(OpCodes.Call, Call("CanvasRectH")));
                    list.Insert(i + 1, new CodeInstruction(OpCodes.Call, Call("CanvasRectW")));
                    j += 2;
                    break;
                }
            }
            return list;
        }
    }
}
