using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using UnityEngine;

namespace RainWorldARFix
{
    public static class Config
    {
        public static int Width = 1280;
        public static int Height = 800;
        public static bool Borderless = true;
        public static float Fov = 1f;
        public static bool? FillRoom;
        public static bool? FillDarkRoom;
        public static bool RoomScroll = true;
        public static bool VanillaCamera;
        public static bool HudCentered = true;
        public static float TextScale = 1f;
        public static bool SkipIntro = true;
        public static KeyCode ToggleKey = KeyCode.F9;

        public static void Load(string path)
        {
            if (!File.Exists(path))
            {
                Log.Write("No INI found: using defaults.");
                return;
            }
            var values = Parse(path);
            Width = Int(values, "Resolution.Width", Width);
            Height = Int(values, "Resolution.Height", Height);
            Borderless = Bool(values, "Resolution.Borderless", Borderless);
            Fov = Mathf.Clamp(Float(values, "View.FOV", Fov), 0.5f, 2f);
            if (values.TryGetValue("View.FillRoom", out string fill) && !fill.Equals("auto", StringComparison.OrdinalIgnoreCase))
                FillRoom = Bool(values, "View.FillRoom", false);
            if (values.TryGetValue("View.FillDarkRoom", out string dark) && !dark.Equals("auto", StringComparison.OrdinalIgnoreCase))
                FillDarkRoom = Bool(values, "View.FillDarkRoom", false);
            RoomScroll = Bool(values, "Camera.RoomScroll", RoomScroll);
            VanillaCamera = values.TryGetValue("Camera.Type", out string type) && type.Equals("Vanilla", StringComparison.OrdinalIgnoreCase);
            HudCentered = Bool(values, "HUD.Centered", HudCentered);
            TextScale = Mathf.Clamp(Float(values, "HUD.TextScale", TextScale), 1f, 2f);
            SkipIntro = Bool(values, "Intro.Skip", SkipIntro);
            if (values.TryGetValue("View.ToggleKey", out string key))
                ToggleKey = key.Equals("None", StringComparison.OrdinalIgnoreCase) || !Enum.TryParse(key, true, out KeyCode code) ? KeyCode.None : code;
        }

        static Dictionary<string, string> Parse(string path)
        {
            string section = "";
            var values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (string raw in File.ReadAllLines(path))
            {
                string line = raw.Split(';', '#')[0].Trim();
                if (line.StartsWith("[") && line.EndsWith("]"))
                    section = line.Substring(1, line.Length - 2).Trim();
                else if (line.Contains("="))
                {
                    string[] pair = line.Split(new[] { '=' }, 2);
                    values[section + "." + pair[0].Trim()] = pair[1].Trim();
                }
            }
            return values;
        }

        static int Int(Dictionary<string, string> values, string key, int fallback) =>
            values.TryGetValue(key, out string text) && int.TryParse(text, out int value) ? value : fallback;

        static float Float(Dictionary<string, string> values, string key, float fallback) =>
            values.TryGetValue(key, out string text) && float.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out float value) ? value : fallback;

        static bool Bool(Dictionary<string, string> values, string key, bool fallback) =>
            values.TryGetValue(key, out string text) ? text.Equals("true", StringComparison.OrdinalIgnoreCase) || text == "1" : fallback;
    }
}
