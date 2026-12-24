using System;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;

namespace RainWorldARFix
{
    public static class Entry
    {
        public static string Folder = "";
        public static byte[] ShaderBundle = new byte[0];

        public static void Init(string folder, IntPtr bundle, int bundleLength)
        {
            Folder = folder;
            ShaderBundle = new byte[bundleLength];
            if (bundleLength > 0)
                Marshal.Copy(bundle, ShaderBundle, 0, bundleLength);
            AppDomain.CurrentDomain.AssemblyResolve += Resolve;
            try
            {
                Mod.Start();
            }
            catch (Exception e)
            {
                Log.Write("Start failed: " + e);
            }
        }

        static Assembly? Resolve(object sender, ResolveEventArgs args)
        {
            string name = new AssemblyName(args.Name).Name + ".dll";
            foreach (string dir in new[] { Path.Combine(Folder, "BepInEx", "core"), Path.Combine(Folder, "BepInEx", "plugins") })
            {
                string path = Path.Combine(dir, name);
                if (File.Exists(path))
                    return Assembly.LoadFrom(path);
            }
            return null;
        }
    }

    public static class Log
    {
        [DllImport("RainWorld_ARFix.asi", CallingConvention = CallingConvention.Cdecl)]
        static extern void ARFixLog([MarshalAs(UnmanagedType.LPStr)] string line);

        public static void Write(string line)
        {
            try
            {
                ARFixLog(line);
            }
            catch
            {
            }
        }
    }
}