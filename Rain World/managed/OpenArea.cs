using System.Runtime.CompilerServices;
using UnityEngine;

namespace RainWorldARFix
{
    public static class OpenArea
    {
        const float TileSize = 20f;
        const float Margin = 40f;
        const float MaxZoom = 2f;

        static readonly ConditionalWeakTable<Room, object> boxes = new ConditionalWeakTable<Room, object>();

        public static bool Enabled => RoomZoom.Auto && (Config.FillDarkRoom ?? Canvas.Game.y > Canvas.DesignHeight);

        public static Rect? Box(Room? room)
        {
            if (!Enabled || room?.Tiles == null)
                return null;
            Rect box = (Rect)boxes.GetValue(room, Measure);
            return box.width > 0f ? box : (Rect?)null;
        }

        public static float Zoom(Room room, Vector2 screen)
        {
            if (!(Box(room) is Rect box))
                return 1f;
            float fit = Mathf.Min(screen.x / box.width, screen.y / box.height);
            return Mathf.Clamp(fit, 1f, MaxZoom);
        }

        public static float Centre(float centre, float view, float roomMin, float roomMax)
        {
            if (roomMax - roomMin <= view)
                return 0.5f * (roomMin + roomMax);
            return Mathf.Clamp(centre, roomMin + 0.5f * view, roomMax - 0.5f * view);
        }

        static object Measure(Room room)
        {
            int width = room.TileWidth;
            int height = room.TileHeight;
            int minX = int.MaxValue, minY = int.MaxValue, maxX = -1, maxY = -1;
            for (int x = 0; x < width; x++)
                for (int y = 0; y < height; y++)
                {
                    if (room.Tiles[x, y].Solid)
                        continue;
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
            if (maxX < 0)
                return new Rect();
            var box = Rect.MinMaxRect(minX * TileSize - Margin, minY * TileSize - Margin, (maxX + 1) * TileSize + Margin, (maxY + 1) * TileSize + Margin);
            Log.Write($"Open area {room.abstractRoom.name}: {box.width}x{box.height} of {width * TileSize}x{height * TileSize}");
            return box;
        }
    }

    public static class RoomZoom
    {
        public static bool Auto = true;

        public static float For(RoomCamera camera, Room room)
        {
            float zoom = 1f / Config.Fov;
            if (!Auto)
                return zoom;
            if (SBCameraScroll.MainMod.Option_DynamicZoom)
            {
                var fields = SBCameraScroll.AbstractRoomMod.GetFields(room.abstractRoom);
                zoom = Mathf.Max(zoom, camera.sSize.x / fields.total_width, camera.sSize.y / fields.total_height);
            }
            return Mathf.Max(zoom, OpenArea.Zoom(room, camera.sSize));
        }

        public static void Toggle(RainWorldGame game)
        {
            foreach (RoomCamera camera in game.cameras)
                SBCameraScroll.RoomCameraMod.Reset_Camera_Zoom(camera);
            Auto = !Auto;
            foreach (RoomCamera camera in game.cameras)
            {
                if (camera.room == null)
                    continue;
                SBCameraScroll.RoomCameraMod.camera_zoom = For(camera, camera.room);
                SBCameraScroll.RoomCameraMod.Apply_Camera_Zoom(camera);
            }
            game.cameras[0].hud?.textPrompt?.AddMessage(Auto ? "Auto zoom on" : "Auto zoom off", 0, 120, false, false);
            Log.Write($"Auto zoom {(Auto ? "on" : "off")}, zoom {SBCameraScroll.RoomCameraMod.camera_zoom:0.000}");
        }
    }
}