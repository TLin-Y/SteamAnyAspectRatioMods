using System;
using System.Runtime.InteropServices;
using System.Text;
using UnityEngine;

namespace RainWorldARFix
{
    public static class GameWindow
    {
        const int GWL_STYLE = -16;
        const int GWL_EXSTYLE = -20;
        const long WS_POPUP = 0x80000000L;
        const long WS_VISIBLE = 0x10000000L;
        const long WS_CLIPSIBLINGS = 0x04000000L;
        const long WS_CLIPCHILDREN = 0x02000000L;
        const long FrameStyles = 0x00C00000L | 0x00040000L | 0x00080000L | 0x00020000L | 0x00010000L;
        const long FrameExStyles = 0x00000001L | 0x00000200L | 0x00020000L | 0x00000100L;
        const uint SWP_NOZORDER = 0x0004;
        const uint SWP_NOACTIVATE = 0x0010;
        const uint SWP_FRAMECHANGED = 0x0020;
        const uint MONITOR_DEFAULTTONEAREST = 2;

        [StructLayout(LayoutKind.Sequential)]
        struct RECT
        {
            public int Left, Top, Right, Bottom;
        }

        [StructLayout(LayoutKind.Sequential)]
        struct MONITORINFO
        {
            public int cbSize;
            public RECT rcMonitor;
            public RECT rcWork;
            public uint dwFlags;
        }

        delegate bool EnumWindowsProc(IntPtr hwnd, IntPtr lParam);

        [DllImport("user32.dll")] static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr hwnd, StringBuilder name, int length);
        [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
        [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW")] static extern IntPtr GetWindowLongPtr(IntPtr hwnd, int index);
        [DllImport("user32.dll", EntryPoint = "SetWindowLongPtrW")] static extern IntPtr SetWindowLongPtr(IntPtr hwnd, int index, IntPtr value);
        [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int width, int height, uint flags);
        [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
        [DllImport("user32.dll")] static extern IntPtr MonitorFromWindow(IntPtr hwnd, uint flags);
        [DllImport("user32.dll")] static extern bool GetMonitorInfo(IntPtr monitor, ref MONITORINFO info);
        [DllImport("ntdll.dll", EntryPoint = "wine_get_host_version")] static extern void WineHostVersion(out IntPtr system, out IntPtr release);

        static IntPtr handle;
        static bool? mac;

        public static bool OnMac
        {
            get
            {
                if (mac == null)
                {
                    try
                    {
                        WineHostVersion(out IntPtr system, out _);
                        mac = Marshal.PtrToStringAnsi(system) == "Darwin";
                    }
                    catch (EntryPointNotFoundException)
                    {
                        mac = false;
                    }
                }
                return mac.Value;
            }
        }

        static IntPtr Handle
        {
            get
            {
                if (handle != IntPtr.Zero)
                    return handle;
                uint self = (uint)System.Diagnostics.Process.GetCurrentProcess().Id;
                var name = new StringBuilder(64);
                EnumWindows((hwnd, _) =>
                {
                    GetWindowThreadProcessId(hwnd, out uint pid);
                    if (pid != self || !IsWindowVisible(hwnd))
                        return true;
                    GetClassName(hwnd, name, name.Capacity);
                    if (name.ToString() != "UnityWndClass")
                        return true;
                    handle = hwnd;
                    return false;
                }, IntPtr.Zero);
                return handle;
            }
        }

        static RECT? Monitor()
        {
            IntPtr hwnd = Handle;
            if (hwnd == IntPtr.Zero)
                return null;
            var info = new MONITORINFO { cbSize = Marshal.SizeOf(typeof(MONITORINFO)) };
            return GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), ref info) ? info.rcMonitor : (RECT?)null;
        }

        public static Vector2 MonitorSize
        {
            get
            {
                RECT? monitor = Monitor();
                if (monitor is RECT m)
                    return new Vector2(m.Right - m.Left, m.Bottom - m.Top);
                return new Vector2(Display.main.systemWidth, Display.main.systemHeight);
            }
        }

        public static Vector2 Size
        {
            get
            {
                Vector2 monitor = MonitorSize;
                if (OnMac || Config.Width <= 0 || Config.Height <= 0)
                    return monitor;
                float scale = Mathf.Min(1f, Mathf.Min(monitor.x / Config.Width, monitor.y / Config.Height));
                return new Vector2(Mathf.Round(Config.Width * scale), Mathf.Round(Config.Height * scale));
            }
        }

        public static void Apply()
        {
            Vector2 size = Size;
            UnityEngine.Screen.SetResolution((int)size.x, (int)size.y, FullScreenMode.Windowed);
            MakeBorderless();
        }

        public static void MakeBorderless()
        {
            if (!Config.Borderless)
                return;
            IntPtr hwnd = Handle;
            if (hwnd == IntPtr.Zero || !(Monitor() is RECT monitor))
                return;
            Vector2 size = Size;
            int width = (int)size.x;
            int height = (int)size.y;
            int x = monitor.Left + (monitor.Right - monitor.Left - width) / 2;
            int y = monitor.Top + (monitor.Bottom - monitor.Top - height) / 2;
            long style = GetWindowLongPtr(hwnd, GWL_STYLE).ToInt64();
            long exStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE).ToInt64();
            GetWindowRect(hwnd, out RECT rect);
            bool framed = (style & FrameStyles) != 0 || (exStyle & FrameExStyles) != 0;
            bool placed = rect.Left == x && rect.Top == y && rect.Right - rect.Left == width && rect.Bottom - rect.Top == height;
            if (!framed && placed)
                return;
            SetWindowLongPtr(hwnd, GWL_STYLE, new IntPtr((style & ~FrameStyles) | WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN));
            SetWindowLongPtr(hwnd, GWL_EXSTYLE, new IntPtr(exStyle & ~FrameExStyles));
            SetWindowPos(hwnd, IntPtr.Zero, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            Log.Write($"Borderless window {width}x{height} at {x},{y}");
        }
    }
}
