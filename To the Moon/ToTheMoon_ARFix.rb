module ARFix
  SCREEN_W = ENV['TTM_ARFIX_WIDTH'].to_i
  BASE_W = 640
  BASE_H = 480
  TILE = 32
  ACTIVE = SCREEN_W > BASE_W
  UI_X = (SCREEN_W - BASE_W) / 2
  STRETCH = SCREEN_W.to_f / BASE_W
  EXTEND = UI_X + BASE_W

  module Layout
    module_function

    def map_pixel_w
      $game_map ? $game_map.width * TILE : BASE_W
    end

    def map_view_x
      w = map_pixel_w
      return UI_X if w <= BASE_W
      w < SCREEN_W ? (SCREEN_W - w) / 2 : 0
    end

    def map_view_w
      w = map_pixel_w
      return BASE_W if w <= BASE_W
      [w, SCREEN_W].min
    end

    def wide_map?
      map_pixel_w > BASE_W
    end

    def max_display_x
      [(map_pixel_w - map_view_w) * 4, 0].max
    end

    def center_x
      (map_view_w / 2 - 16) * 4
    end

    def ui_shift
      map_view_x - UI_X
    end

    def full_screen_rect?(r)
      r.x == 0 && r.y == 0 && r.width == BASE_W && r.height == BASE_H
    end
  end

  module Constants
    module_function

    def set(owner, name, value)
      owner.send(:remove_const, name) if owner.const_defined?(name, false)
      owner.const_set(name, value)
    end

    def update_camera
      set(::Game_Player, :CENTER_X, Layout.center_x) if defined?(::Game_Player)
    end

    def widen(name, value)
      return unless Object.const_defined?(name, false)
      set(Object, name, value) if Object.const_get(name) < value
    end

    def update_ranges
      half_columns = SCREEN_W / TILE / 2
      widen(:PLAYER_RANGE_WIDTH, half_columns + 20)
      widen(:MAP_RANGE_WIDTH, half_columns + 10)
    end
  end

  module Art
    module_function

    def close?(a, b, tolerance)
      (a.red - b.red).abs <= tolerance && (a.green - b.green).abs <= tolerance &&
        (a.blue - b.blue).abs <= tolerance && (a.alpha - b.alpha).abs <= tolerance
    end

    def remember(bitmap, key)
      value = bitmap.instance_variable_get(key)
      return value unless value.nil?
      bitmap.instance_variable_set(key, yield)
    end

    def screen_sized?(bitmap)
      bitmap && !bitmap.disposed? && bitmap.width >= BASE_W && bitmap.height >= BASE_H / 2
    end

    def same_color_rows?(bitmap)
      return false unless screen_sized?(bitmap)
      remember(bitmap, :@arfix_same_rows) do
        (0...bitmap.height).step([bitmap.height / 60, 1].max).all? do |y|
          first = bitmap.get_pixel(0, y)
          (4...bitmap.width).step(4).all? { |x| close?(first, bitmap.get_pixel(x, y), 6) }
        end
      end
    end

    def smooth_opaque_edge?(bitmap, x)
      prev = nil
      (0...bitmap.height).step(2).all? do |y|
        c = bitmap.get_pixel(x, y)
        ok = c.alpha >= 128 && (prev.nil? || close?(prev, c, 16))
        prev = c
        ok
      end
    end

    def opaque_edge?(bitmap, x)
      (0...bitmap.height).step(2).all? { |y| bitmap.get_pixel(x, y).alpha >= 128 }
    end

    def widened(bitmap)
      return nil unless screen_sized?(bitmap) && bitmap.width == BASE_W && bitmap.height >= BASE_H
      wide = remember(bitmap, :@arfix_widened) do
        last = BASE_W - 1
        if smooth_opaque_edge?(bitmap, 0) && smooth_opaque_edge?(bitmap, last)
          widen_with(bitmap) { |w, side, x| w.stretch_blt(side, bitmap, Rect.new(x, 0, 1, bitmap.height)) }
        elsif opaque_edge?(bitmap, 0) && opaque_edge?(bitmap, last)
          widen_with(bitmap) { |w, side, _x| w.fill_rect(side, Color.new(0, 0, 0)) }
        else
          false
        end
      end
      wide && !wide.disposed? ? wide : nil
    end

    def widen_with(bitmap)
      h = bitmap.height
      w = Bitmap.new(BASE_W + EXTEND * 2, h)
      yield w, Rect.new(0, 0, EXTEND, h), 0
      w.blt(EXTEND, 0, bitmap, bitmap.rect)
      yield w, Rect.new(EXTEND + BASE_W, 0, EXTEND, h), BASE_W - 1
      w
    end
  end

  module ViewportLayout
    def initialize(*args)
      super
      arfix_place(rect)
    end

    def rect=(r)
      arfix_place(r)
    end

    def arfix_place(r)
      if Layout.full_screen_rect?(r)
        arfix_layout(:screen)
      else
        arfix_layout(:ui, Rect.new(r.x + UI_X, r.y, r.width, r.height))
      end
    end

    def arfix_layout(kind, r = nil)
      @arfix_kind = kind
      @arfix_base_x = kind == :screen ? -UI_X : 0
      r = Rect.new(0, 0, SCREEN_W, BASE_H) if kind == :screen
      r = Rect.new(Layout.map_view_x, 0, Layout.map_view_w, BASE_H) if kind == :map
      arfix_native_rect(r)
      self.ox = @arfix_ox || 0
    end

    def arfix_kind
      @arfix_kind
    end

    def ox=(v)
      @arfix_ox = v
      arfix_native_ox(v + @arfix_base_x.to_i)
      v
    end

    def ox
      @arfix_ox || 0
    end
  end

  module ScreenSpace
    def arfix_screen_space?
      vp = viewport
      vp.nil? || vp.arfix_kind == :screen
    end

    def arfix_offset
      viewport.nil? ? UI_X : 0
    end

    def arfix_stretch?
      false
    end

    def arfix_apply_x
      lx = @arfix_x || 0
      zoom = @arfix_zoom_x || 1.0
      if !arfix_screen_space?
        arfix_native_x(lx)
        arfix_native_zoom_x(zoom)
      elsif arfix_stretch?
        arfix_native_x(arfix_offset + (BASE_W / 2 + (lx - BASE_W / 2) * STRETCH).round)
        arfix_native_zoom_x(zoom * STRETCH)
      else
        arfix_native_x(lx + arfix_offset)
        arfix_native_zoom_x(zoom)
      end
    end

    def initialize(*args)
      super
      arfix_apply_x
    end

    def x=(v)
      @arfix_x = v
      arfix_apply_x
      v
    end

    def x
      @arfix_x || 0
    end
  end

  module WindowOffset
    include ScreenSpace
  end

  module SpriteOffset
    include ScreenSpace

    def bitmap=(b)
      screen = !@arfix_plain && b && arfix_screen_space?
      @arfix_stretch = screen && Art.same_color_rows?(b)
      wide = screen && !@arfix_stretch ? Art.widened(b) : nil
      @arfix_source = wide ? b : nil
      super(wide || b)
      arfix_apply_ox
      arfix_apply_x
      b
    end

    def bitmap
      @arfix_source || super
    end

    def arfix_stretch?
      @arfix_stretch
    end

    def arfix_apply_ox
      arfix_native_ox((@arfix_ox || 0) + (@arfix_source ? EXTEND : 0))
    end

    def ox=(v)
      @arfix_ox = v
      arfix_apply_ox
      v
    end

    def ox
      @arfix_ox || 0
    end

    def zoom_x=(v)
      @arfix_zoom_x = v
      arfix_apply_x
      v
    end

    def zoom_x
      @arfix_zoom_x || 1.0
    end
  end

  module GameMapView
    def setup(map_id)
      super
      Constants.update_camera
    end

    def scroll_right(distance)
      return super unless Layout.wide_map?
      @display_x = [@display_x + distance, Layout.max_display_x].min
    end
  end

  module GamePlayerView
    def center(x, y)
      super
      return unless Layout.wide_map?
      $game_map.display_x = [0, [x * 128 - Layout.center_x, Layout.max_display_x].min].max
    end
  end

  module CharacterScreen
    def screen_x
      $arfix_ui_coords ? super + Layout.ui_shift : super
    end
  end

  def self.with_ui_coords
    old = $arfix_ui_coords
    $arfix_ui_coords = true
    yield
  ensure
    $arfix_ui_coords = old
  end

  module MessageCoordinates
    def reset_window(*args)
      ARFix.with_ui_coords { super }
    end
  end

  module InterpreterCoordinates
    def command_122
      ARFix.with_ui_coords { super }
    end
  end

  module SpritesetView
    def initialize(*args)
      super
      Constants.update_ranges
      Constants.update_camera
      @viewport1.arfix_layout(:map)
      extra = (Layout.map_view_w + BASE_W - 1) / BASE_W - 1
      @arfix_weathers = Array.new(extra) { @weather.class.new(@viewport1) }
      arfix_sync_weather
    end

    def update
      super
      arfix_sync_weather
    end

    def dispose
      (@arfix_weathers || []).each(&:dispose)
      @arfix_weathers = []
      super
    end

    def arfix_sync_weather
      (@arfix_weathers || []).each_with_index do |w, i|
        w.type = $game_screen.weather_type
        w.max = $game_screen.weather_max
        w.ox = $game_map.display_x / 4 - BASE_W * (i + 1)
        w.oy = $game_map.display_y / 4
        w.update
      end
    end
  end

  module MouseCoordinates
    def pos
      x, y = super
      return [x, y] if x.nil? || [x, y] == [-20, -20]
      [x - UI_X, y]
    end

    def grid
      return nil if @pos.nil?
      x = (@pos[0] - Layout.ui_shift + $game_map.display_x / 4) / TILE
      y = (@pos[1] + $game_map.display_y / 4) / TILE
      $mouse_x = x
      $mouse_y = y
      [x, y]
    end
  end

  module Curtains
    module_function

    def sprites
      if @sprites.nil? || @sprites.any?(&:disposed?)
        black = Bitmap.new(UI_X, BASE_H)
        black.fill_rect(black.rect, Color.new(0, 0, 0))
        @sprites = [-UI_X, BASE_W].map do |lx|
          s = Sprite.new
          s.instance_variable_set(:@arfix_plain, true)
          s.bitmap = black
          s.x = lx
          s.z = 20000
          s
        end
      end
      @sprites
    end

    def update
      show = !(defined?(::Scene_Map) && $scene.is_a?(::Scene_Map))
      sprites.each { |s| s.visible = show }
    end
  end

  GAME_HOOKS = {
    'Game_Map' => [GameMapView],
    'Game_Player' => [GamePlayerView],
    'Game_Character' => [CharacterScreen],
    'Spriteset_Map' => [SpritesetView],
    'Window_Message' => [MessageCoordinates],
    'Window_Slave' => [MessageCoordinates],
    'Interpreter' => [InterpreterCoordinates],
  }
  SINGLETON_HOOKS = { 'Mouse' => [MouseCoordinates] }

  def self.attach_game_hooks
    return if @game_hooks_attached
    @game_hooks_attached = true
    GAME_HOOKS.each do |name, mods|
      next unless Object.const_defined?(name)
      owner = Object.const_get(name)
      mods.each { |m| owner.send(:prepend, m) unless owner.ancestors.include?(m) }
    end
    SINGLETON_HOOKS.each do |name, mods|
      next unless Object.const_defined?(name)
      owner = Object.const_get(name).singleton_class
      mods.each { |m| owner.send(:prepend, m) unless owner.ancestors.include?(m) }
    end
    Bitmap.class_eval do
      alias_method :arfix_dispose, :dispose
      def dispose
        wide = @arfix_widened
        wide.dispose if wide && !wide.disposed?
        arfix_dispose
      end
    end
    Graphics.singleton_class.class_eval do
      alias_method :arfix_update, :update
      def update(*args)
        ARFix::Curtains.update
        arfix_update(*args)
      end
    end
  end

  def self.install
    Sprite.class_eval do
      alias_method :arfix_native_x, :x=
      alias_method :arfix_native_ox, :ox=
      alias_method :arfix_native_zoom_x, :zoom_x=
    end
    Window.class_eval do
      alias_method :arfix_native_x, :x=
      def arfix_native_zoom_x(_v)
      end
      unless method_defined?(:viewport)
        def viewport
          nil
        end
      end
    end
    Viewport.class_eval do
      alias_method :arfix_native_ox, :ox=
      alias_method :arfix_native_rect, :rect=
    end
    Viewport.send(:prepend, ViewportLayout)
    Window.send(:prepend, WindowOffset)
    Sprite.send(:prepend, SpriteOffset)
    NilClass.send(:define_method, :eval) do |source, scope = nil, file = '(eval)', line = 1|
      ARFix.attach_game_hooks if source.is_a?(String) && source.include?('$scene.main')
      (scope || TOPLEVEL_BINDING).eval(source, file, line)
    end
  end

  install if ACTIVE
end
