#include "ui.h"
#include "app_config.h"
#include "i2c_bus.h"

#include "driver/gpio.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include <string.h>

#define UI_WIDTH APP_LCD_VIEW_WIDTH
#define UI_HEIGHT APP_LCD_VIEW_HEIGHT

#define UI_MARGIN 6
#define UI_STATUS_BAR_HEIGHT 20
#define UI_FOOTER_HEIGHT 14

#define COLOR_BG 0x0000
#define COLOR_TEXT 0xFFFF
#define COLOR_STATUS_BG 0x07E0
#define COLOR_STATUS_TEXT 0x0000
#define COLOR_RED 0xF800
#define COLOR_GREEN 0x07E0
#define COLOR_BLUE 0x001F
#define COLOR_YELLOW 0xFFE0
#define COLOR_CYAN 0x07FF
#define COLOR_MAGENTA 0xF81F
#define COLOR_GRAY 0x8410

#define KEY_BACKSPACE 0x2a
#define KEY_TAB 0x2b
#define KEY_ENTER 0x28
#define KEY_LEFT_CTRL 0x80
#define KEY_LEFT_SHIFT 0x81
#define KEY_LEFT_ALT 0x82
#define KEY_LEFT_META 0x83
#define KEY_CAPSLOCK 0x84

typedef struct {
    const char value_first;
    const char value_second;
} key_value_t;

static const key_value_t key_value_map[4][14] = {
    {{'`', '~'}, {'1', '!'}, {'2', '@'}, {'3', '#'}, {'4', '$'}, {'5', '%'}, {'6', '^'},
     {'7', '&'}, {'8', '*'}, {'9', '('}, {'0', ')'}, {'-', '_'}, {'=', '+'}, {KEY_BACKSPACE, KEY_BACKSPACE}},
    {{KEY_TAB, KEY_TAB}, {'q', 'Q'}, {'w', 'W'}, {'e', 'E'}, {'r', 'R'}, {'t', 'T'}, {'y', 'Y'},
     {'u', 'U'}, {'i', 'I'}, {'o', 'O'}, {'p', 'P'}, {'[', '{'}, {']', '}'}, {'\\', '|'}},
    {{KEY_LEFT_SHIFT, KEY_LEFT_SHIFT}, {KEY_CAPSLOCK, KEY_CAPSLOCK}, {'a', 'A'}, {'s', 'S'}, {'d', 'D'},
     {'f', 'F'}, {'g', 'G'}, {'h', 'H'}, {'j', 'J'}, {'k', 'K'}, {'l', 'L'}, {';', ':'},
     {'\'', '\"'}, {KEY_ENTER, KEY_ENTER}},
    {{KEY_LEFT_CTRL, KEY_LEFT_CTRL}, {KEY_LEFT_META, KEY_LEFT_META}, {KEY_LEFT_ALT, KEY_LEFT_ALT}, {'z', 'Z'},
     {'x', 'X'}, {'c', 'C'}, {'v', 'V'}, {'b', 'B'}, {'n', 'N'}, {'m', 'M'}, {',', '<'},
     {'.', '>'}, {'/', '?'}, {' ', ' '}},
};

static const uint8_t font5x7[96][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x00, 0x07, 0x00, 0x07, 0x00},
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12},
    {0x23, 0x13, 0x08, 0x64, 0x62}, {0x36, 0x49, 0x55, 0x22, 0x50},
    {0x00, 0x05, 0x03, 0x00, 0x00}, {0x00, 0x1C, 0x22, 0x41, 0x00},
    {0x00, 0x41, 0x22, 0x1C, 0x00}, {0x14, 0x08, 0x3E, 0x08, 0x14},
    {0x08, 0x08, 0x3E, 0x08, 0x08}, {0x00, 0x50, 0x30, 0x00, 0x00},
    {0x08, 0x08, 0x08, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
    {0x20, 0x10, 0x08, 0x04, 0x02}, {0x3E, 0x51, 0x49, 0x45, 0x3E},
    {0x00, 0x42, 0x7F, 0x40, 0x00}, {0x42, 0x61, 0x51, 0x49, 0x46},
    {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30},
    {0x01, 0x71, 0x09, 0x05, 0x03}, {0x36, 0x49, 0x49, 0x49, 0x36},
    {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x00, 0x56, 0x36, 0x00, 0x00}, {0x08, 0x14, 0x22, 0x41, 0x00},
    {0x14, 0x14, 0x14, 0x14, 0x14}, {0x00, 0x41, 0x22, 0x14, 0x08},
    {0x02, 0x01, 0x51, 0x09, 0x06}, {0x32, 0x49, 0x79, 0x41, 0x3E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36},
    {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C},
    {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
    {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01},
    {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x04, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F},
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06},
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F},
    {0x7F, 0x20, 0x18, 0x20, 0x7F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x03, 0x04, 0x78, 0x04, 0x03}, {0x61, 0x51, 0x49, 0x45, 0x43},
    {0x00, 0x7F, 0x41, 0x41, 0x00}, {0x02, 0x04, 0x08, 0x10, 0x20},
    {0x00, 0x41, 0x41, 0x7F, 0x00}, {0x04, 0x02, 0x01, 0x02, 0x04},
    {0x40, 0x40, 0x40, 0x40, 0x40}, {0x00, 0x01, 0x02, 0x04, 0x00},
    {0x20, 0x54, 0x54, 0x54, 0x78}, {0x7F, 0x48, 0x44, 0x44, 0x38},
    {0x38, 0x44, 0x44, 0x44, 0x20}, {0x38, 0x44, 0x44, 0x48, 0x7F},
    {0x38, 0x54, 0x54, 0x54, 0x18}, {0x08, 0x7E, 0x09, 0x01, 0x02},
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, {0x7F, 0x08, 0x04, 0x04, 0x78},
    {0x00, 0x44, 0x7D, 0x40, 0x00}, {0x20, 0x40, 0x44, 0x3D, 0x00},
    {0x7F, 0x10, 0x28, 0x44, 0x00}, {0x00, 0x41, 0x7F, 0x40, 0x00},
    {0x7C, 0x04, 0x18, 0x04, 0x78}, {0x7C, 0x08, 0x04, 0x04, 0x78},
    {0x38, 0x44, 0x44, 0x44, 0x38}, {0x7C, 0x14, 0x14, 0x14, 0x08},
    {0x08, 0x14, 0x14, 0x18, 0x7C}, {0x7C, 0x08, 0x04, 0x04, 0x08},
    {0x48, 0x54, 0x54, 0x54, 0x20}, {0x04, 0x3F, 0x44, 0x40, 0x20},
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, {0x1C, 0x20, 0x40, 0x20, 0x1C},
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, {0x44, 0x28, 0x10, 0x28, 0x44},
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, {0x44, 0x64, 0x54, 0x4C, 0x44},
    {0x00, 0x08, 0x36, 0x41, 0x00}, {0x00, 0x00, 0x7F, 0x00, 0x00},
    {0x00, 0x41, 0x36, 0x08, 0x00}, {0x08, 0x08, 0x2A, 0x1C, 0x08},
    {0x08, 0x1C, 0x2A, 0x08, 0x08},
};

static esp_lcd_panel_handle_t s_panel;
static uint16_t* s_fb;
static char g_status[24] = "BOOT";
static char g_subtitle[192] = "";
static char g_input[128] = "";
static bool g_dirty = true;
static bool g_shift = false;
static bool g_test_pattern = false;
static bool g_nav_enabled = true;

static bool map_nav_key(uint8_t row, uint8_t col, ui_event_t* ev) {
    if (!ev) return false;
    if (row == 2 && col == 11) {
        ev->type = UI_EVENT_UP;
        return true;
    }
    if (row == 3 && col == 11) {
        ev->type = UI_EVENT_DOWN;
        return true;
    }
    if (row == 3 && col == 10) {
        ev->type = UI_EVENT_LEFT;
        return true;
    }
    if (row == 3 && col == 12) {
        ev->type = UI_EVENT_RIGHT;
        return true;
    }
    return false;
}

static void fb_clear(uint16_t color) {
    if (!s_fb) return;
    for (int i = 0; i < UI_WIDTH * UI_HEIGHT; ++i) {
        s_fb[i] = color;
    }
}

static void fb_set_pixel(int x, int y, uint16_t color) {
    if (x < 0 || y < 0 || x >= UI_WIDTH || y >= UI_HEIGHT) {
        return;
    }
    s_fb[y * UI_WIDTH + x] = color;
}

static void fb_fill_rect(int x, int y, int w, int h, uint16_t color) {
    if (!s_fb) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > UI_WIDTH) { w = UI_WIDTH - x; }
    if (y + h > UI_HEIGHT) { h = UI_HEIGHT - y; }
    if (w <= 0 || h <= 0) return;
    for (int yy = y; yy < y + h; ++yy) {
        uint16_t* row = &s_fb[yy * UI_WIDTH + x];
        for (int xx = 0; xx < w; ++xx) {
            row[xx] = color;
        }
    }
}

static void fb_draw_rect(int x, int y, int w, int h, uint16_t color) {
    if (w <= 0 || h <= 0) return;
    fb_fill_rect(x, y, w, 1, color);
    fb_fill_rect(x, y + h - 1, w, 1, color);
    fb_fill_rect(x, y, 1, h, color);
    fb_fill_rect(x + w - 1, y, 1, h, color);
}

static void draw_char(int x, int y, char c, uint16_t color, int scale) {
    if (c < 32 || c > 126) {
        return;
    }
    const uint8_t* glyph = font5x7[c - 32];
    for (int col = 0; col < 5; ++col) {
        uint8_t line = glyph[col];
        for (int row = 0; row < 7; ++row) {
            if (line & (1 << row)) {
                for (int sx = 0; sx < scale; ++sx) {
                    for (int sy = 0; sy < scale; ++sy) {
                        fb_set_pixel(x + col * scale + sx, y + row * scale + sy, color);
                    }
                }
            }
        }
    }
}

static int text_width(const char* text, int scale) {
    int width = 0;
    for (size_t i = 0; text[i]; ++i) {
        if (text[i] == '\n') {
            break;
        }
        width += 6 * scale;
    }
    return width;
}

static void draw_text(int x, int y, const char* text, uint16_t color, int scale, int max_w, int max_h) {
    int cursor_x = x;
    int cursor_y = y;
    int line_h = 8 * scale;
    for (size_t i = 0; text[i]; ++i) {
        char c = text[i];
        if (c == '\n') {
            cursor_y += line_h;
            cursor_x = x;
            if (cursor_y + line_h > y + max_h) {
                return;
            }
            continue;
        }
        if (cursor_x + (6 * scale) > x + max_w) {
            cursor_y += line_h;
            cursor_x = x;
            if (cursor_y + line_h > y + max_h) {
                return;
            }
        }
        draw_char(cursor_x, cursor_y, c, color, scale);
        cursor_x += (6 * scale);
    }
}

static void ui_draw_test_pattern(void) {
    fb_clear(COLOR_BG);

    uint16_t bars[] = {COLOR_RED, COLOR_GREEN, COLOR_BLUE, COLOR_YELLOW, COLOR_CYAN, COLOR_MAGENTA, COLOR_TEXT};
    int bar_count = (int)(sizeof(bars) / sizeof(bars[0]));
    int bar_w = UI_WIDTH / bar_count;
    int bar_h = UI_HEIGHT / 2;
    for (int i = 0; i < bar_count; ++i) {
        int x = i * bar_w;
        int w = (i == bar_count - 1) ? (UI_WIDTH - x) : bar_w;
        fb_fill_rect(x, 0, w, bar_h, bars[i]);
    }

    uint16_t grays[] = {COLOR_BG, 0x4208, COLOR_GRAY, 0xC618, COLOR_TEXT};
    int gray_count = (int)(sizeof(grays) / sizeof(grays[0]));
    int gray_w = UI_WIDTH / gray_count;
    for (int i = 0; i < gray_count; ++i) {
        int x = i * gray_w;
        int w = (i == gray_count - 1) ? (UI_WIDTH - x) : gray_w;
        fb_fill_rect(x, bar_h, w, UI_HEIGHT - bar_h, grays[i]);
    }

    fb_draw_rect(0, 0, UI_WIDTH, UI_HEIGHT, COLOR_TEXT);
    fb_fill_rect(UI_WIDTH / 2, 0, 1, UI_HEIGHT, COLOR_TEXT);
    fb_fill_rect(0, UI_HEIGHT / 2, UI_WIDTH, 1, COLOR_TEXT);

    draw_text(UI_MARGIN, 2, "LCD TEST", COLOR_TEXT, 1, UI_WIDTH - (2 * UI_MARGIN), 12);
    draw_text(UI_MARGIN, UI_HEIGHT - 10, "BACKSPACE to exit", COLOR_TEXT, 1, UI_WIDTH - (2 * UI_MARGIN), 12);
    draw_text(2, 2 + 12, "TL", COLOR_TEXT, 1, 24, 12);
    draw_text(UI_WIDTH - 20, 2 + 12, "TR", COLOR_TEXT, 1, 24, 12);
    draw_text(2, UI_HEIGHT - 22, "BL", COLOR_TEXT, 1, 24, 12);
    draw_text(UI_WIDTH - 20, UI_HEIGHT - 22, "BR", COLOR_TEXT, 1, 24, 12);
}

static void ui_render(void) {
    if (!s_panel || !s_fb) return;
    if (g_test_pattern) {
        ui_draw_test_pattern();
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, UI_WIDTH, UI_HEIGHT, s_fb);
        g_dirty = false;
        return;
    }

    fb_clear(COLOR_BG);

    fb_fill_rect(0, 0, UI_WIDTH, UI_STATUS_BAR_HEIGHT, COLOR_STATUS_BG);
    int status_w = text_width(g_status, 2);
    int status_x = (UI_WIDTH - status_w) / 2;
    if (status_x < UI_MARGIN) status_x = UI_MARGIN;
    draw_text(status_x, 2, g_status, COLOR_STATUS_TEXT, 2, UI_WIDTH - (2 * UI_MARGIN), UI_STATUS_BAR_HEIGHT);

    int body_y = UI_STATUS_BAR_HEIGHT + UI_MARGIN;
    int body_h = UI_HEIGHT - UI_STATUS_BAR_HEIGHT - UI_FOOTER_HEIGHT - (2 * UI_MARGIN);
    if (body_h > 0 && g_subtitle[0]) {
        draw_text(UI_MARGIN, body_y, g_subtitle, COLOR_TEXT, 1, UI_WIDTH - (2 * UI_MARGIN), body_h);
    }

    int footer_y = UI_HEIGHT - UI_FOOTER_HEIGHT;
    fb_fill_rect(0, footer_y - 2, UI_WIDTH, UI_FOOTER_HEIGHT + 2, COLOR_BG);
    if (g_input[0]) {
        draw_text(UI_MARGIN, footer_y, g_input, COLOR_TEXT, 1, UI_WIDTH - (2 * UI_MARGIN), UI_FOOTER_HEIGHT);
    }

    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, UI_WIDTH, UI_HEIGHT, s_fb);
    g_dirty = false;
}

static esp_err_t tca8418_write(uint8_t reg, uint8_t val) {
    return i2c_bus_write_reg(APP_KB_I2C_ADDR, reg, val);
}

static esp_err_t tca8418_read(uint8_t reg, uint8_t* out, size_t len) {
    return i2c_bus_read_reg(APP_KB_I2C_ADDR, reg, out, len);
}

static void tca8418_init(void) {
    tca8418_write(0x23, 0x00);
    tca8418_write(0x24, 0x00);
    tca8418_write(0x25, 0x00);
    tca8418_write(0x20, 0xFF);
    tca8418_write(0x21, 0xFF);
    tca8418_write(0x22, 0xFF);
    tca8418_write(0x26, 0x00);
    tca8418_write(0x27, 0x00);
    tca8418_write(0x28, 0x00);
    tca8418_write(0x1A, 0xFF);
    tca8418_write(0x1B, 0xFF);
    tca8418_write(0x1C, 0xFF);
    tca8418_write(0x1D, 0x7F);
    tca8418_write(0x1E, 0xFF);
    tca8418_write(0x1F, 0x00);
    tca8418_write(0x02, 0x03);
}

static uint8_t tca8418_available(void) {
    uint8_t val = 0;
    tca8418_read(0x03, &val, 1);
    return val & 0x0F;
}

static uint8_t tca8418_get_event(void) {
    uint8_t val = 0;
    tca8418_read(0x04, &val, 1);
    return val;
}

static void raw_event_to_key(uint8_t event, uint8_t* out_row, uint8_t* out_col, bool* pressed) {
    *pressed = ((event & 0x80) == 0);
    uint8_t code = (event & 0x7F);
    if (code == 0) {
        *out_row = 0xFF;
        *out_col = 0xFF;
        return;
    }
    code -= 1;
    uint8_t raw_row = code / 10;
    uint8_t raw_col = code % 10;
    uint8_t col = raw_row * 2;
    if (raw_col > 3) {
        col++;
    }
    uint8_t row = (raw_col + 4) % 4;
    *out_row = row;
    *out_col = col;
}

static char key_to_char(uint8_t row, uint8_t col, bool shift) {
    if (row >= 4 || col >= 14) {
        return 0;
    }
    key_value_t kv = key_value_map[row][col];
    return shift ? kv.value_second : kv.value_first;
}

static void display_init(void) {
    gpio_set_direction(APP_LCD_BL, GPIO_MODE_OUTPUT);
    gpio_set_level(APP_LCD_BL, 1);

    spi_bus_config_t buscfg = {
        .sclk_io_num = APP_LCD_SCLK,
        .mosi_io_num = APP_LCD_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = UI_WIDTH * UI_HEIGHT * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(APP_LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_handle_t io_handle;
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = APP_LCD_DC,
        .cs_gpio_num = APP_LCD_CS,
        .pclk_hz = 40000000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)APP_LCD_HOST, &io_config, &io_handle));

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = APP_LCD_RST,
        .color_space = ESP_LCD_COLOR_SPACE_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io_handle, &panel_config, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    esp_lcd_panel_invert_color(s_panel, true);
    int gap_x = APP_LCD_OFFSET_X;
    int gap_y = APP_LCD_OFFSET_Y;
#if APP_LCD_SWAP_XY
    int tmp = gap_x;
    gap_x = gap_y;
    gap_y = tmp;
#endif
    esp_lcd_panel_set_gap(s_panel, gap_x, gap_y);
    esp_lcd_panel_swap_xy(s_panel, APP_LCD_SWAP_XY);
    esp_lcd_panel_mirror(s_panel, APP_LCD_MIRROR_X, APP_LCD_MIRROR_Y);
    esp_lcd_panel_disp_on_off(s_panel, true);

    s_fb = heap_caps_malloc(UI_WIDTH * UI_HEIGHT * sizeof(uint16_t), MALLOC_CAP_DMA);
    if (s_fb) {
        fb_clear(COLOR_BG);
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, UI_WIDTH, UI_HEIGHT, s_fb);
    }
}

void ui_init(void) {
    ESP_ERROR_CHECK(i2c_bus_init());
    tca8418_init();
    display_init();
    ui_render();
}

void ui_set_status(const char* status) {
    if (!status) return;
    strncpy(g_status, status, sizeof(g_status) - 1);
    g_status[sizeof(g_status) - 1] = 0;
    g_dirty = true;
}

void ui_set_subtitle(const char* subtitle) {
    if (!subtitle) {
        g_subtitle[0] = 0;
    } else {
        strncpy(g_subtitle, subtitle, sizeof(g_subtitle) - 1);
        g_subtitle[sizeof(g_subtitle) - 1] = 0;
    }
    g_dirty = true;
}

void ui_set_input(const char* input) {
    if (!input) {
        g_input[0] = '\0';
    } else {
        strncpy(g_input, input, sizeof(g_input) - 1);
        g_input[sizeof(g_input) - 1] = '\0';
    }
    g_dirty = true;
}

void ui_set_test_pattern(bool enable) {
    g_test_pattern = enable;
    g_dirty = true;
}

void ui_set_nav_enabled(bool enabled) {
    g_nav_enabled = enabled;
}

void ui_flush(void) {
    if (g_dirty) {
        ui_render();
    }
}

bool ui_poll_event(ui_event_t* ev) {
    if (!ev) return false;
    ev->type = UI_EVENT_NONE;
    ev->ch = 0;

    while (tca8418_available()) {
        uint8_t event = tca8418_get_event();
        uint8_t row = 0;
        uint8_t col = 0;
        bool pressed = false;
        raw_event_to_key(event, &row, &col, &pressed);
        if (row == 0xFF || col == 0xFF) {
            continue;
        }
        char key = key_to_char(row, col, g_shift);

        if (key == KEY_LEFT_SHIFT) {
            g_shift = pressed;
            continue;
        }
        if (!pressed) {
            continue;
        }

        if (g_nav_enabled) {
            if (map_nav_key(row, col, ev)) {
                break;
            }
        }

        if (key == KEY_ENTER) {
            ev->type = UI_EVENT_ENTER;
            break;
        }
        if (key == KEY_BACKSPACE) {
            ev->type = UI_EVENT_BACKSPACE;
            break;
        }
        if (key == KEY_TAB) {
            ev->type = UI_EVENT_TAB;
            break;
        }
        if (key >= 32 && key < 127) {
            ev->type = UI_EVENT_CHAR;
            ev->ch = key;
            break;
        }
    }

    tca8418_write(0x02, 0x03);
    if (g_dirty) {
        ui_render();
    }
    return ev->type != UI_EVENT_NONE;
}
