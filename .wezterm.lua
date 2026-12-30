local wezterm = require 'wezterm'
local act = wezterm.action
local config = wezterm.config_builder()

-- Mặc định mở thẳng vào Ubuntu (WSL)
config.default_domain = 'WSL:Ubuntu'
-- Bắt đầu ở home của Linux (~) thay vì C:\Users\ADMIN
config.wsl_domains = wezterm.default_wsl_domains()
for _, domain in ipairs(config.wsl_domains) do
  domain.default_cwd = '~'
end

---------------------------------------------------------------------------
-- THEME: light/dark theo chế độ màu của Windows
---------------------------------------------------------------------------
-- Thứ tự màu ansi/brights: đen, đỏ, xanh lá, vàng, xanh dương, tím, xanh lơ, trắng
-- dir_bg/dir_fg: nền và chữ của thư mục ghi được khi chạy ls (dùng trong ~/.bashrc)
local palettes = {
  -- VS Code "2026 Light" + màu chữ GitHub Light
  light = {
    fg = '#1F2328',
    bg = '#FFFFFF',
    cursor = '#202020',
    selection = 'rgba(0, 105, 204, 0.25)',
    split = '#CECECE',
    bar = '#FAFAFD',
    tab_fg = '#202020',
    tab_dim = '#606060',
    dir_bg = '#DDF4FF',
    dir_fg = '#0550AE',
    ansi = { '#24292F', '#CF222E', '#116329', '#4D2D00', '#0969DA', '#8250DF', '#1B7C83', '#6E7781' },
    brights = { '#57606A', '#A40E26', '#1A7F37', '#633C01', '#218BFF', '#A475F9', '#3192AA', '#8C959F' },
  },
  -- VS Code "2026 Dark" + màu chữ GitHub Dark đã làm dịu
  dark = {
    fg = '#BBBEBF',
    bg = '#121314',
    cursor = '#BBBEBF',
    selection = 'rgba(57, 148, 188, 0.35)',
    split = '#3A3B3C',
    bar = '#191A1B',
    tab_fg = '#BBBEBF',
    tab_dim = '#8C8C8C',
    dir_bg = '#1B2D40',
    dir_fg = '#8DB4DA',
    ansi = { '#484F58', '#D9736B', '#57A05F', '#BF9540', '#5F97D3', '#A384D0', '#4FA3AB', '#A4ABB3' },
    brights = { '#6E7681', '#E0958C', '#6DB577', '#CDA657', '#7FAEDD', '#B99BDB', '#6BB8BF', '#C6CACE' },
  },
}

-- Theme theo Windows (Settings > Personalization > Colors)
local function theme_by_windows()
  local appearance = wezterm.gui and wezterm.gui.get_appearance() or 'Dark'
  return appearance:find 'Dark' and 'dark' or 'light'
end

-- Theme đổi tay chỉ giữ đến lần Windows đổi chế độ kế tiếp
local function wanted_theme()
  local auto = theme_by_windows()
  if wezterm.GLOBAL.theme_manual_during ~= auto then
    wezterm.GLOBAL.theme_manual = nil
  end
  return wezterm.GLOBAL.theme_manual or auto
end

local current_theme = wanted_theme()
local p = palettes[current_theme]
local active_tab = { bg_color = p.bg, fg_color = p.tab_fg }
local inactive_tab = { bg_color = p.bar, fg_color = p.tab_dim }

config.colors = {
  foreground = p.fg,
  background = p.bg,
  cursor_bg = p.cursor,
  cursor_border = p.cursor,
  cursor_fg = p.bg,
  selection_bg = p.selection,
  selection_fg = 'none',
  split = p.split,
  ansi = p.ansi,
  brights = p.brights,
  indexed = { [17] = p.dir_bg, [18] = p.dir_fg },
  tab_bar = {
    background = p.bar,
    active_tab = active_tab,
    inactive_tab = inactive_tab,
    inactive_tab_hover = active_tab,
    new_tab = inactive_tab,
    new_tab_hover = active_tab,
    inactive_tab_edge = p.split,
  },
}
config.window_frame = {
  active_titlebar_bg = p.bar,
  inactive_titlebar_bg = p.bar,
}

---------------------------------------------------------------------------
-- THANH TIÊU ĐỀ: bỏ title bar của Windows, gộp nút vào thanh tab
---------------------------------------------------------------------------
config.window_decorations = 'INTEGRATED_BUTTONS|RESIZE'
config.integrated_title_button_style = 'Windows'
config.integrated_title_buttons = { 'Hide', 'Maximize', 'Close' }
-- Thanh tab phải luôn hiện vì các nút nằm trong đó
config.enable_tab_bar = true
config.hide_tab_bar_if_only_one_tab = false
config.use_fancy_tab_bar = true

-- Tên tab: ưu tiên tên tự đặt, còn "wslhost.exe" thì hiện "WSL"
local function get_title(tab)
  if tab.tab_title and #tab.tab_title > 0 then
    return tab.tab_title
  end
  return (tab.active_pane.title:gsub('wslhost%.exe', 'WSL'))
end

wezterm.on('format-tab-title', function(tab)
  return ' ' .. (tab.tab_index + 1) .. ': ' .. get_title(tab) .. ' '
end)

-- Tiêu đề cửa sổ, vẫn hiện ở taskbar và Alt+Tab
wezterm.on('format-window-title', function(tab)
  return get_title(tab)
end)

-- WezTerm tự nạp lại config khi Windows đổi chế độ màu.
-- Dự phòng: kiểm tra lại lúc cửa sổ hoạt động
wezterm.on('update-status', function()
  if wanted_theme() ~= current_theme then
    wezterm.reload_configuration()
  end
end)

-- Đổi tay light <-> dark
local toggle_theme = wezterm.action_callback(function()
  wezterm.GLOBAL.theme_manual = current_theme == 'dark' and 'light' or 'dark'
  wezterm.GLOBAL.theme_manual_during = theme_by_windows()
  wezterm.reload_configuration()
end)

---------------------------------------------------------------------------
-- PHÍM TẮT
---------------------------------------------------------------------------
-- Phóng to cửa sổ, bấm lần nữa để thu lại
local toggle_maximize = wezterm.action_callback(function(window)
  local dims = window:get_dimensions()
  if dims.is_full_screen then
    return
  end
  if dims.pixel_width >= wezterm.gui.screens().active.width then
    window:restore()
  else
    window:maximize()
  end
end)

config.keys = {
  -- Đổi light/dark
  { key = 'd', mods = 'CTRL|ALT', action = toggle_theme },
  -- Toàn màn hình / phóng to cửa sổ
  { key = 'F11', mods = 'NONE', action = act.ToggleFullScreen },
  { key = 'F11', mods = 'SHIFT', action = toggle_maximize },
  -- H: chia trên/dưới, pane mới nằm bên dưới (WezTerm gọi là SplitVertical)
  { key = 'h', mods = 'CTRL|ALT', action = act.SplitVertical { domain = 'CurrentPaneDomain' } },
  -- V: chia trái/phải, pane mới nằm bên phải (WezTerm gọi là SplitHorizontal)
  { key = 'v', mods = 'CTRL|ALT', action = act.SplitHorizontal { domain = 'CurrentPaneDomain' } },
  -- Chuyển qua lại giữa các pane trong cùng một tab
  { key = 'Tab', mods = 'CTRL', action = act.ActivatePaneDirection 'Next' },
  -- Đóng pane đang chọn (có hỏi xác nhận)
  { key = 'w', mods = 'CTRL|ALT', action = act.CloseCurrentPane { confirm = true } },
  -- Dán từ clipboard Windows
  { key = 'v', mods = 'CTRL', action = act.PasteFrom 'Clipboard' },
  -- Mở tab mới
  { key = 't', mods = 'CTRL|SHIFT', action = act.SpawnTab 'CurrentPaneDomain' },
}

return config
