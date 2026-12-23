using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;

public static class AARLoader
{
    static string dir;

    static void Log(string s)
    {
        try { File.AppendAllText(Path.Combine(dir, "AARLoader.log"), DateTime.Now.ToString("HH:mm:ss.fff ") + s + Environment.NewLine); }
        catch { }
    }

    static Dictionary<string, string> ReadIni(string path)
    {
        var values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        if (!File.Exists(path)) return values;
        string section = "";
        foreach (var raw in File.ReadAllLines(path))
        {
            var line = raw.Trim();
            if (line.Length == 0 || line[0] == ';' || line[0] == '#') continue;
            if (line[0] == '[') { section = line.Trim('[', ']').Trim(); continue; }
            int eq = line.IndexOf('=');
            if (eq > 0) values[section + "." + line.Substring(0, eq).Trim()] = line.Substring(eq + 1).Trim();
        }
        return values;
    }

    static Assembly ResolveXnaToFna(object sender, ResolveEventArgs e)
    {
        var name = new AssemblyName(e.Name).Name;
        if (name.StartsWith("Microsoft.Xna.Framework", StringComparison.Ordinal))
        {
            var fna = AppDomain.CurrentDomain.GetAssemblies().FirstOrDefault(a => a.GetName().Name == "FNA");
            if (fna == null && File.Exists(Path.Combine(dir, "FNA.dll"))) fna = Assembly.LoadFrom(Path.Combine(dir, "FNA.dll"));
            return fna;
        }
        var local = Path.Combine(dir, name + ".dll");
        return File.Exists(local) ? Assembly.LoadFrom(local) : null;
    }

    static void Prepare()
    {
        dir = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('/', '\\');
        File.WriteAllText(Path.Combine(dir, "AARLoader.log"), "");
        AppDomain.CurrentDomain.AssemblyResolve += ResolveXnaToFna;
    }

    static void RunMod()
    {
        var ini = ReadIni(Path.Combine(dir, "AARLoader.ini"));
        string modFile, modType, modMethod;
        if (!ini.TryGetValue("Mod.Assembly", out modFile) || !ini.TryGetValue("Mod.Type", out modType) || !ini.TryGetValue("Mod.Method", out modMethod))
        {
            Log("AARLoader.ini has no [Mod] Assembly/Type/Method, game runs unmodded");
            return;
        }
        try
        {
            var start = Assembly.LoadFrom(Path.Combine(dir, modFile)).GetType(modType, true).GetMethod(modMethod, BindingFlags.Public | BindingFlags.Static);
            Log("mod started: " + modFile);
            Log(modType + "." + modMethod + " returned " + start.Invoke(null, new object[] { dir }));
        }
        catch (Exception ex) { Log("mod failed: " + ex); }
    }

    public static void Init()
    {
        Prepare();
        Log("started by aar_preload.so in " + dir);
        RunMod();
    }
}
