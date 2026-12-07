#define _DEFAULT_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define MAX_INPUTS 64
#define NOTE_CAPACITY 2048
#define TERMINAL_ROWS 5

enum app_id {
    APP_NONE,
    APP_FILES,
    APP_NOTES,
    APP_TERMINAL,
    APP_COMPASS,
    APP_SETTINGS,
    APP_ABOUT
};

struct framebuffer {
    int fd;
    uint8_t *memory;
    size_t memory_size;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t bits_per_pixel;
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
};

struct input_device {
    int fd;
    int absolute_x;
    int absolute_y;
    struct input_absinfo x_info;
    struct input_absinfo y_info;
};

static struct framebuffer fb;
static uint32_t *canvas;
static struct input_device inputs[MAX_INPUTS];
static size_t input_count;
static int tty_fd = -1;
static int previous_tty_mode = KD_TEXT;
static int running = 1;
static int mouse_x;
static int mouse_y;
static int mouse_down;
static int shift_down;
static int caps_lock;
static int active_app = APP_NONE;
static int open_menu = -1;
static int maximized;
static int dragging;
static int window_x;
static int window_y;
static int drag_x;
static int drag_y;
static int selected_theme;
static int selected_wallpaper;
static char note_text[NOTE_CAPACITY] = "A bright idea starts somewhere...";
static size_t note_length = sizeof("A bright idea starts somewhere...") - 1;
static char terminal_input[160];
static size_t terminal_length;
static char terminal_history[TERMINAL_ROWS][160];
static char terminal_output[TERMINAL_ROWS][192];
static unsigned int terminal_count;

static const char *app_names[] = {
    "Desktop", "Peel Files", "Notes", "Bunch Terminal",
    "Compass", "System Settings", "About bananaOS"
};

static const int dock_apps[] = {
    APP_FILES, APP_NOTES, APP_TERMINAL, APP_COMPASS, APP_SETTINGS
};

static uint32_t rgb(unsigned int r, unsigned int g, unsigned int b)
{
    return ((r & 255U) << 16) | ((g & 255U) << 8) | (b & 255U);
}

static uint32_t mix(uint32_t a, uint32_t b, unsigned int amount)
{
    unsigned int inverse = 255U - amount;
    unsigned int ar = (a >> 16) & 255U;
    unsigned int ag = (a >> 8) & 255U;
    unsigned int ab = a & 255U;
    unsigned int br = (b >> 16) & 255U;
    unsigned int bg = (b >> 8) & 255U;
    unsigned int bb = b & 255U;
    return rgb((ar * inverse + br * amount) / 255U,
               (ag * inverse + bg * amount) / 255U,
               (ab * inverse + bb * amount) / 255U);
}

static uint32_t pack_channel(unsigned int value, struct fb_bitfield field)
{
    uint64_t maximum;
    if (field.length == 0)
        return 0;
    maximum = field.length >= 32 ? UINT32_MAX : ((1ULL << field.length) - 1ULL);
    return (uint32_t)(((value * maximum + 127U) / 255U) << field.offset);
}

static void put_pixel(int x, int y, uint32_t color)
{
    if (x < 0 || y < 0 || (uint32_t)x >= fb.width || (uint32_t)y >= fb.height)
        return;
    canvas[(size_t)y * fb.width + (uint32_t)x] = color;
}

static uint32_t get_pixel(int x, int y)
{
    if (x < 0 || y < 0 || (uint32_t)x >= fb.width || (uint32_t)y >= fb.height)
        return 0;
    return canvas[(size_t)y * fb.width + (uint32_t)x];
}

static void fill_rect(int x, int y, int width, int height, uint32_t color)
{
    int end_x = x + width;
    int end_y = y + height;
    int row;
    int col;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (end_x > (int)fb.width) end_x = (int)fb.width;
    if (end_y > (int)fb.height) end_y = (int)fb.height;
    for (row = y; row < end_y; row++)
        for (col = x; col < end_x; col++)
            put_pixel(col, row, color);
}

static void glass_rect(int x, int y, int width, int height, uint32_t color,
                       unsigned int opacity)
{
    int end_x = x + width;
    int end_y = y + height;
    int row;
    int col;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (end_x > (int)fb.width) end_x = (int)fb.width;
    if (end_y > (int)fb.height) end_y = (int)fb.height;
    for (row = y; row < end_y; row++)
        for (col = x; col < end_x; col++)
            put_pixel(col, row, mix(get_pixel(col, row), color, opacity));
}

static void round_rect(int x, int y, int width, int height, int radius,
                       uint32_t color, unsigned int opacity)
{
    int row;
    int col;
    for (row = 0; row < height; row++) {
        for (col = 0; col < width; col++) {
            int cx = col < radius ? radius : (col >= width - radius ? width - radius - 1 : col);
            int cy = row < radius ? radius : (row >= height - radius ? height - radius - 1 : row);
            int dx = col - cx;
            int dy = row - cy;
            if (dx * dx + dy * dy > radius * radius)
                continue;
            if (opacity == 255)
                put_pixel(x + col, y + row, color);
            else
                put_pixel(x + col, y + row, mix(get_pixel(x + col, y + row), color, opacity));
        }
    }
}

static void draw_line(int x0, int y0, int x1, int y1, uint32_t color)
{
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        put_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        if (2 * error >= dy) {
            error += dy;
            x0 += sx;
        }
        if (2 * error <= dx) {
            error += dx;
            y0 += sy;
        }
    }
}

static void fill_circle(int cx, int cy, int radius, uint32_t color)
{
    int y;
    for (y = -radius; y <= radius; y++) {
        int x;
        for (x = -radius; x <= radius; x++)
            if (x * x + y * y <= radius * radius)
                put_pixel(cx + x, cy + y, color);
    }
}

static const uint8_t *glyph(char character)
{
    static const uint8_t letters[36][7] = {
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
        {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
        {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17},
        {14,4,4,4,4,4,14}, {7,2,2,2,18,18,12},
        {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
        {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
        {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4},
        {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
        {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31},
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
        {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30},
        {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14}
    };
    static const uint8_t blank[7] = {0,0,0,0,0,0,0};
    char upper = character;
    if (upper >= 'a' && upper <= 'z')
        upper = (char)(upper - 'a' + 'A');
    if (upper >= 'A' && upper <= 'Z')
        return letters[upper - 'A'];
    if (upper >= '0' && upper <= '9')
        return letters[26 + upper - '0'];
    return blank;
}

static void draw_char(int x, int y, char character, uint32_t color, int scale)
{
    const uint8_t *rows = glyph(character);
    int row;
    for (row = 0; row < 7; row++) {
        int col;
        for (col = 0; col < 5; col++) {
            if (rows[row] & (1U << (4 - col)))
                fill_rect(x + col * scale, y + row * scale, scale, scale, color);
        }
    }
    if (character == '.') fill_rect(x + scale, y + 6 * scale, scale, scale, color);
    if (character == ':') {
        fill_rect(x + scale, y + 2 * scale, scale, scale, color);
        fill_rect(x + scale, y + 5 * scale, scale, scale, color);
    }
    if (character == '-') fill_rect(x + scale, y + 3 * scale, 3 * scale, scale, color);
    if (character == '_') fill_rect(x, y + 6 * scale, 5 * scale, scale, color);
    if (character == '!') {
        fill_rect(x + 2 * scale, y, scale, 5 * scale, color);
        fill_rect(x + 2 * scale, y + 6 * scale, scale, scale, color);
    }
    if (character == '?') {
        draw_line(x + scale, y + scale, x + 3 * scale, y, color);
        draw_line(x + 3 * scale, y, x + 4 * scale, y + 2 * scale, color);
        fill_rect(x + 2 * scale, y + 3 * scale, scale, scale, color);
        fill_rect(x + 2 * scale, y + 6 * scale, scale, scale, color);
    }
}

static int text_width(const char *text, int scale)
{
    return (int)strlen(text) * 6 * scale;
}

static void draw_text(int x, int y, const char *text, uint32_t color, int scale)
{
    while (*text) {
        draw_char(x, y, *text, color, scale);
        x += 6 * scale;
        text++;
    }
}

static void draw_centered(int x, int y, int width, const char *text,
                          uint32_t color, int scale)
{
    draw_text(x + (width - text_width(text, scale)) / 2, y, text, color, scale);
}

static void draw_wallpaper(void)
{
    uint32_t top = selected_wallpaper == 1 ? rgb(203, 181, 111) :
                   selected_wallpaper == 2 ? rgb(115, 137, 153) : rgb(104, 183, 157);
    uint32_t bottom = selected_wallpaper == 1 ? rgb(36, 82, 72) :
                      selected_wallpaper == 2 ? rgb(49, 61, 91) : rgb(24, 70, 91);
    uint32_t ridge = selected_wallpaper == 1 ? rgb(228, 210, 145) :
                     selected_wallpaper == 2 ? rgb(182, 191, 181) : rgb(188, 226, 190);
    uint32_t deep = selected_wallpaper == 1 ? rgb(38, 89, 80) :
                    selected_wallpaper == 2 ? rgb(53, 70, 96) : rgb(20, 67, 91);
    uint32_t y;
    for (y = 0; y < fb.height; y++) {
        unsigned int amount = fb.height > 1 ? (y * 255U) / (fb.height - 1U) : 0;
        uint32_t base = mix(top, bottom, amount);
        int x;
        for (x = 0; x < (int)fb.width; x++) {
            double wave = (double)fb.height * 0.29 +
                          (double)x * 0.17 +
                          sin((double)x * 0.009) * (double)fb.height * 0.06;
            uint32_t color = base;
            if ((double)y < wave)
                color = mix(base, ridge, (unsigned int)(42 + 22 * sin(x * 0.004)));
            else if ((double)y < wave + (double)fb.height * 0.11)
                color = mix(base, deep, 60);
            else if ((double)y > (double)fb.height * 0.63)
                color = mix(base, deep, 70);
            put_pixel(x, (int)y, color);
        }
    }
}

static void draw_banana(int x, int y, int size)
{
    uint32_t yellow = rgb(231, 179, 54);
    draw_line(x + size / 5, y + size / 5, x + size / 2, y + size / 3, yellow);
    draw_line(x + size / 2, y + size / 3, x + size * 4 / 5, y + size / 6, yellow);
    draw_line(x + size / 5, y + size / 5, x + size / 4, y + size * 3 / 5, yellow);
    draw_line(x + size / 4, y + size * 3 / 5, x + size / 2, y + size * 4 / 5, yellow);
    draw_line(x + size / 2, y + size * 4 / 5, x + size * 4 / 5, y + size / 6, yellow);
}

static void draw_icon(int center_x, int center_y, int app)
{
    uint32_t white = rgb(250, 250, 237);
    uint32_t green = rgb(51, 104, 88);
    uint32_t yellow = rgb(232, 183, 65);
    int left = center_x - 17;
    int top = center_y - 17;
    round_rect(left, top, 34, 34, 8, rgb(245, 247, 233), 255);
    if (app == APP_FILES) {
        round_rect(left + 6, top + 10, 22, 16, 3, yellow, 255);
        fill_rect(left + 7, top + 8, 9, 4, yellow);
        fill_rect(left + 7, top + 14, 20, 2, rgb(255, 225, 141));
    } else if (app == APP_NOTES) {
        round_rect(left + 9, top + 5, 17, 24, 3, white, 255);
        fill_rect(left + 10, top + 10, 15, 2, yellow);
        fill_rect(left + 12, top + 16, 11, 1, rgb(119, 158, 143));
        fill_rect(left + 12, top + 20, 11, 1, rgb(119, 158, 143));
    } else if (app == APP_TERMINAL) {
        round_rect(left + 4, top + 6, 26, 22, 4, green, 255);
        draw_text(left + 8, top + 13, ">_", rgb(234, 244, 215), 1);
    } else if (app == APP_COMPASS) {
        fill_circle(center_x, center_y, 13, rgb(99, 174, 160));
        fill_circle(center_x, center_y, 9, white);
        draw_line(center_x, center_y - 7, center_x + 5, center_y + 5, yellow);
        draw_line(center_x + 5, center_y + 5, center_x - 4, center_y + 2, yellow);
        draw_line(center_x - 4, center_y + 2, center_x, center_y - 7, yellow);
    } else if (app == APP_SETTINGS) {
        fill_circle(center_x, center_y, 11, rgb(177, 205, 184));
        fill_circle(center_x, center_y, 4, rgb(70, 115, 96));
        draw_line(center_x - 13, center_y, center_x - 8, center_y, green);
        draw_line(center_x + 8, center_y, center_x + 13, center_y, green);
        draw_line(center_x, center_y - 13, center_x, center_y - 8, green);
        draw_line(center_x, center_y + 8, center_x, center_y + 13, green);
    } else {
        draw_banana(left + 2, top + 1, 30);
    }
}

static void draw_dock(void)
{
    int icon_size = 48;
    int gap = 12;
    int padding = 12;
    int count = (int)(sizeof(dock_apps) / sizeof(dock_apps[0]));
    int width = padding * 2 + count * icon_size + (count - 1) * gap;
    int x = ((int)fb.width - width) / 2;
    int y = (int)fb.height - 70;
    int i;
    round_rect(x, y, width, 59, 15, rgb(234, 244, 232), 151);
    fill_rect(x + 2, y + 2, width - 4, 1, rgb(255, 255, 255));
    for (i = 0; i < count; i++) {
        int cx = x + padding + i * (icon_size + gap) + icon_size / 2;
        int cy = y + 26;
        round_rect(cx - 21, cy - 21, 42, 42, 11, rgb(246, 249, 238), 205);
        draw_icon(cx, cy, dock_apps[i]);
        if (active_app == dock_apps[i])
            fill_circle(cx, y + 53, 2, rgb(48, 96, 78));
        if (mouse_y > y - 18 && mouse_y < y + 8 && abs(mouse_x - cx) < 23) {
            int label_width = text_width(app_names[dock_apps[i]], 1) + 12;
            round_rect(cx - label_width / 2, y - 26, label_width, 17, 5,
                       rgb(246, 249, 238), 225);
            draw_centered(cx - label_width / 2, y - 21, label_width,
                          app_names[dock_apps[i]], rgb(45, 70, 59), 1);
        }
    }
}

static void draw_clock(void)
{
    time_t now = time(NULL);
    struct tm local;
    char text[64];
    if (localtime_r(&now, &local) == NULL) {
        strcpy(text, "bananaOS");
    } else {
        strftime(text, sizeof(text), "%a %H:%M", &local);
    }
    draw_text((int)fb.width - text_width(text, 1) - 15, 13, text,
              selected_theme ? rgb(232, 240, 230) : rgb(42, 62, 54), 1);
}

static void draw_menubar(void)
{
    uint32_t surface = selected_theme ? rgb(37, 56, 49) : rgb(245, 249, 241);
    uint32_t ink = selected_theme ? rgb(235, 242, 231) : rgb(39, 62, 53);
    glass_rect(0, 0, (int)fb.width, 34, surface, 215);
    fill_rect(0, 33, (int)fb.width, 1, selected_theme ?
              rgb(79, 99, 86) : rgb(222, 234, 222));
    draw_banana(10, 3, 25);
    draw_text(39, 13, "banana", ink, 1);
    draw_text(112, 13, "File", ink, 1);
    draw_text(151, 13, "Edit", ink, 1);
    draw_text(192, 13, "View", ink, 1);
    draw_text(239, 13, "Window", ink, 1);
    draw_clock();
    if (open_menu >= 0) {
        const char *items[] = {"Peel Files", "System Settings", "About bananaOS", "Close menu"};
        int menu_x = open_menu == 0 ? 8 : 108;
        int menu_y = 38;
        int menu_width = 170;
        int i;
        round_rect(menu_x, menu_y, menu_width, 104, 8,
                   selected_theme ? rgb(40, 59, 51) : rgb(248, 250, 244), 244);
        for (i = 0; i < 4; i++)
            draw_text(menu_x + 12, menu_y + 13 + i * 22, items[i], ink, 1);
    }
}

static void draw_window(void)
{
    int width = maximized ? (int)fb.width - 24 : (int)fb.width * 3 / 5;
    int height = maximized ? (int)fb.height - 112 : (int)fb.height * 3 / 5;
    int x = maximized ? 12 : window_x;
    int y = maximized ? 45 : window_y;
    uint32_t surface = selected_theme ? rgb(34, 50, 44) : rgb(249, 251, 246);
    uint32_t ink = selected_theme ? rgb(228, 238, 226) : rgb(47, 68, 58);
    uint32_t muted = selected_theme ? rgb(166, 189, 171) : rgb(105, 130, 116);
    if (width < 380) width = (int)fb.width - 20;
    if (height < 260) height = (int)fb.height - 100;
    if (x + width > (int)fb.width - 8) x = (int)fb.width - width - 8;
    if (y + height > (int)fb.height - 82) y = (int)fb.height - height - 82;
    round_rect(x, y, width, height, 12, rgb(10, 35, 40), 88);
    round_rect(x, y, width, height - 5, 11, surface, 244);
    glass_rect(x + 1, y + 1, width - 2, 39,
               selected_theme ? rgb(45, 65, 55) : rgb(242, 246, 238), 235);
    fill_rect(x + 1, y + 39, width - 2, 1,
              selected_theme ? rgb(64, 82, 70) : rgb(226, 233, 223));
    fill_circle(x + 17, y + 19, 5, rgb(224, 120, 97));
    fill_circle(x + 34, y + 19, 5, rgb(223, 180, 77));
    fill_circle(x + 51, y + 19, 5, rgb(104, 177, 118));
    draw_centered(x, y + 16, width, app_names[active_app], ink, 1);

    if (active_app == APP_FILES) {
        draw_text(x + 22, y + 61, "Favorites", muted, 1);
        draw_text(x + 24, y + 87, "Home", ink, 1);
        draw_text(x + 24, y + 109, "Documents", ink, 1);
        draw_text(x + 24, y + 131, "Pictures", ink, 1);
        fill_rect(x + 145, y + 50, 1, height - 63,
                  selected_theme ? rgb(67, 85, 72) : rgb(222, 231, 220));
        draw_text(x + 168, y + 65, "Welcome.txt", ink, 2);
        draw_text(x + 168, y + 102, "Coastline", ink, 2);
        draw_text(x + 168, y + 139, "Banana colors", ink, 2);
        draw_text(x + 168, y + 164, "A little sunshine for your desktop.", muted, 1);
    } else if (active_app == APP_NOTES) {
        draw_text(x + 24, y + 62, "A little note", ink, 2);
        {
            int tx = x + 24;
            int ty = y + 100;
            size_t i;
            for (i = 0; i < note_length && ty < y + height - 24; i++) {
                if (note_text[i] == '\n' || tx > x + width - 54) {
                    tx = x + 24;
                    ty += 17;
                    if (note_text[i] == '\n') continue;
                }
                draw_char(tx, ty, note_text[i], muted, 1);
                tx += 6;
            }
        }
        draw_text(x + 24, y + height - 25, "Type to write  |  Backspace to edit", muted, 1);
    } else if (active_app == APP_TERMINAL) {
        int row;
        int start = terminal_count > TERMINAL_ROWS ? (int)(terminal_count - TERMINAL_ROWS) : 0;
        draw_text(x + 20, y + 61, "Bunch Terminal  -  type help", muted, 1);
        for (row = start; row < (int)terminal_count; row++) {
            int slot = row % TERMINAL_ROWS;
            draw_text(x + 20, y + 88 + (row - start) * 22, "$", rgb(228, 182, 68), 1);
            draw_text(x + 34, y + 88 + (row - start) * 22,
                      terminal_history[slot], ink, 1);
            draw_text(x + 34, y + 100 + (row - start) * 22,
                      terminal_output[slot], muted, 1);
        }
        draw_text(x + 20, y + height - 34, "$", rgb(228, 182, 68), 1);
        draw_text(x + 34, y + height - 34, terminal_input, ink, 1);
        if ((time(NULL) % 2) == 0)
            fill_rect(x + 34 + text_width(terminal_input, 1), y + height - 35, 6, 9, ink);
    } else if (active_app == APP_COMPASS) {
        draw_centered(x, y + 91, width, "Compass", ink, 3);
        draw_centered(x, y + 140, width, "A light on the horizon.", muted, 1);
        draw_centered(x, y + 162, width, "Browser engine integration is a later milestone.", muted, 1);
        round_rect(x + width / 5, y + 198, width * 3 / 5, 30, 8,
                   selected_theme ? rgb(54, 75, 64) : rgb(231, 239, 229), 255);
        draw_text(x + width / 5 + 12, y + 210, "banana://start", muted, 1);
    } else if (active_app == APP_SETTINGS) {
        draw_text(x + 25, y + 65, "Make it yours", ink, 2);
        draw_text(x + 25, y + 108, "Appearance", ink, 1);
        draw_text(x + 260, y + 108, selected_theme ? "Dark" : "Light", muted, 1);
        draw_text(x + 25, y + 151, "Wallpaper", ink, 1);
        draw_text(x + 260, y + 151,
                  selected_wallpaper == 1 ? "Golden hour" :
                  selected_wallpaper == 2 ? "Dusk" : "Lagoon", muted, 1);
        draw_text(x + 25, y + 194, "T: change theme   W: change wallpaper", muted, 1);
    } else {
        draw_banana(x + width / 2 - 20, y + 66, 42);
        draw_centered(x, y + 121, width, "bananaOS", ink, 3);
        draw_centered(x, y + 166, width, "A small, independent x86_64 operating system.", muted, 1);
        draw_centered(x, y + 188, width, "Made with care and a little sunshine.", muted, 1);
    }
}

static void draw_pointer(void)
{
    uint32_t edge = rgb(22, 47, 48);
    uint32_t face = rgb(252, 251, 238);
    int i;
    for (i = 0; i < 13; i++) {
        draw_line(mouse_x, mouse_y, mouse_x + i / 2, mouse_y + i, edge);
        if (i > 1)
            draw_line(mouse_x + 1, mouse_y + 1, mouse_x + i / 2, mouse_y + i - 1, face);
    }
}

static void draw_frame(void)
{
    draw_wallpaper();
    if (active_app != APP_NONE)
        draw_window();
    draw_menubar();
    draw_dock();
    draw_pointer();
}

static void flush_frame(void)
{
    uint32_t y;
    unsigned int bytes_per_pixel = fb.bits_per_pixel / 8;
    for (y = 0; y < fb.height; y++) {
        uint32_t x;
        uint8_t *line = fb.memory + (size_t)y * fb.stride;
        for (x = 0; x < fb.width; x++) {
            uint32_t color = canvas[(size_t)y * fb.width + x];
            uint32_t pixel = pack_channel((color >> 16) & 255U, fb.var.red) |
                             pack_channel((color >> 8) & 255U, fb.var.green) |
                             pack_channel(color & 255U, fb.var.blue) |
                             pack_channel(255, fb.var.transp);
            memcpy(line + (size_t)x * bytes_per_pixel, &pixel, bytes_per_pixel);
        }
    }
}

static int open_framebuffer(void)
{
    fb.fd = open("/dev/fb0", O_RDWR);
    if (fb.fd < 0) {
        perror("banana-desktop: open /dev/fb0");
        return -1;
    }
    if (ioctl(fb.fd, FBIOGET_FSCREENINFO, &fb.fix) < 0 ||
        ioctl(fb.fd, FBIOGET_VSCREENINFO, &fb.var) < 0) {
        perror("banana-desktop: framebuffer information");
        return -1;
    }
    if (fb.fix.type != FB_TYPE_PACKED_PIXELS ||
        (fb.var.bits_per_pixel != 16 && fb.var.bits_per_pixel != 24 &&
         fb.var.bits_per_pixel != 32)) {
        fprintf(stderr, "banana-desktop: unsupported framebuffer format\n");
        return -1;
    }
    fb.width = fb.var.xres;
    fb.height = fb.var.yres;
    fb.stride = fb.fix.line_length;
    fb.bits_per_pixel = fb.var.bits_per_pixel;
    fb.memory_size = fb.fix.smem_len;
    if (fb.memory_size == 0)
        fb.memory_size = (size_t)fb.stride * fb.height;
    fb.memory = mmap(NULL, fb.memory_size, PROT_READ | PROT_WRITE, MAP_SHARED, fb.fd, 0);
    if (fb.memory == MAP_FAILED) {
        fb.memory = NULL;
        perror("banana-desktop: mmap framebuffer");
        return -1;
    }
    if (fb.width < 640 || fb.height < 480) {
        fprintf(stderr, "banana-desktop: display must be at least 640x480\n");
        return -1;
    }
    canvas = calloc((size_t)fb.width * fb.height, sizeof(*canvas));
    if (canvas == NULL) {
        perror("banana-desktop: allocate screen buffer");
        return -1;
    }
    return 0;
}

static void open_input_devices(void)
{
    int number;
    for (number = 0; number < MAX_INPUTS; number++) {
        char path[32];
        struct input_device device;
        snprintf(path, sizeof(path), "/dev/input/event%d", number);
        device.fd = open(path, O_RDONLY | O_NONBLOCK);
        if (device.fd < 0)
            continue;
        device.absolute_x = ioctl(device.fd, EVIOCGABS(ABS_X), &device.x_info) == 0;
        device.absolute_y = ioctl(device.fd, EVIOCGABS(ABS_Y), &device.y_info) == 0;
        inputs[input_count++] = device;
    }
    if (input_count == 0)
        fprintf(stderr, "banana-desktop: no /dev/input/event devices; mouse and keyboard unavailable\n");
}

static int window_bounds(int *x, int *y, int *width, int *height)
{
    if (active_app == APP_NONE)
        return 0;
    *width = maximized ? (int)fb.width - 24 : (int)fb.width * 3 / 5;
    *height = maximized ? (int)fb.height - 112 : (int)fb.height * 3 / 5;
    *x = maximized ? 12 : window_x;
    *y = maximized ? 45 : window_y;
    if (*width < 380) *width = (int)fb.width - 20;
    if (*height < 260) *height = (int)fb.height - 100;
    if (*x + *width > (int)fb.width - 8) *x = (int)fb.width - *width - 8;
    if (*y + *height > (int)fb.height - 82) *y = (int)fb.height - *height - 82;
    return 1;
}

static void launch_app(int app)
{
    if (app < APP_FILES || app > APP_ABOUT)
        return;
    active_app = app;
    open_menu = -1;
    maximized = 0;
    window_x = ((int)fb.width - (int)fb.width * 3 / 5) / 2;
    window_y = ((int)fb.height - (int)fb.height * 3 / 5) / 2 - 12;
    if (window_y < 48) window_y = 48;
}

static void handle_click(int x, int y)
{
    int dock_count = (int)(sizeof(dock_apps) / sizeof(dock_apps[0]));
    int dock_width = 24 * 2 + dock_count * 48 + (dock_count - 1) * 12;
    int dock_x = ((int)fb.width - dock_width) / 2;
    int dock_y = (int)fb.height - 70;
    int menu_x = open_menu == 0 ? 8 : 108;
    if (open_menu >= 0 && x >= menu_x && x < menu_x + 170 && y >= 38 && y < 142) {
        int choice = (y - 38) / 22;
        open_menu = -1;
        if (choice == 0) launch_app(APP_FILES);
        else if (choice == 1) launch_app(APP_SETTINGS);
        else if (choice == 2) launch_app(APP_ABOUT);
        return;
    }
    if (y <= 33) {
        if (x < 100) open_menu = open_menu == 0 ? -1 : 0;
        else if (x < 290) open_menu = open_menu == 1 ? -1 : 1;
        else open_menu = -1;
        return;
    }
    open_menu = -1;
    if (y >= dock_y - 8 && y < dock_y + 59 && x >= dock_x && x < dock_x + dock_width) {
        int index = (x - dock_x - 24) / 60;
        if (index >= 0 && index < dock_count)
            launch_app(dock_apps[index]);
        return;
    }
    if (active_app != APP_NONE) {
        int wx, wy, ww, wh;
        if (window_bounds(&wx, &wy, &ww, &wh) && x >= wx && x < wx + ww &&
            y >= wy && y < wy + wh) {
            if (y < wy + 39) {
                if (x < wx + 27) active_app = APP_NONE;
                else if (x < wx + 44) {
                    active_app = APP_NONE;
                    maximized = 0;
                } else if (x < wx + 62) {
                    maximized = !maximized;
                } else if (!maximized) {
                    dragging = 1;
                    drag_x = x - window_x;
                    drag_y = y - window_y;
                }
            } else if (active_app == APP_SETTINGS && y >= wy + 90 && y < wy + 132) {
                selected_theme = !selected_theme;
            } else if (active_app == APP_SETTINGS && y >= wy + 133 && y < wy + 176) {
                selected_wallpaper = (selected_wallpaper + 1) % 3;
            }
        }
    }
}

static char key_character(unsigned int code)
{
    static const unsigned short letters[] = {
        KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
        KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
        KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z
    };
    static const char *symbols = "1234567890";
    static const unsigned short digits[] = {
        KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0
    };
    size_t i;
    for (i = 0; i < sizeof(letters) / sizeof(letters[0]); i++)
        if (code == letters[i])
            return (char)((shift_down || caps_lock) ? 'A' + (int)i : 'a' + (int)i);
    for (i = 0; i < sizeof(digits) / sizeof(digits[0]); i++)
        if (code == digits[i])
            return shift_down ? ")!@#$%^&*("[i] : symbols[i];
    if (code == KEY_SPACE) return ' ';
    if (code == KEY_DOT) return shift_down ? '>' : '.';
    if (code == KEY_COMMA) return shift_down ? '<' : ',';
    if (code == KEY_MINUS) return shift_down ? '_' : '-';
    if (code == KEY_APOSTROPHE) return shift_down ? '"' : '\'';
    if (code == KEY_SLASH) return shift_down ? '?' : '/';
    if (code == KEY_EQUAL) return shift_down ? '+' : '=';
    return 0;
}

static void terminal_command(void)
{
    unsigned int slot = terminal_count % TERMINAL_ROWS;
    const char *output = "";
    terminal_input[terminal_length] = '\0';
    snprintf(terminal_history[slot], sizeof(terminal_history[slot]), "%s", terminal_input);
    if (strcmp(terminal_input, "help") == 0)
        output = "help  clear  date  uname  ls";
    else if (strcmp(terminal_input, "uname") == 0)
        output = "bananaOS x86_64";
    else if (strcmp(terminal_input, "ls") == 0)
        output = "Documents  Pictures  Notes";
    else if (strcmp(terminal_input, "clear") == 0) {
        terminal_count = 0;
        terminal_length = 0;
        terminal_input[0] = '\0';
        return;
    } else if (strcmp(terminal_input, "date") == 0) {
        static char date_text[96];
        time_t now = time(NULL);
        snprintf(date_text, sizeof(date_text), "%s", ctime(&now));
        date_text[strcspn(date_text, "\n")] = '\0';
        output = date_text;
    } else if (terminal_input[0] != '\0') {
        output = "Command not found. Type help.";
    }
    snprintf(terminal_output[slot], sizeof(terminal_output[slot]), "%s", output);
    terminal_count++;
    terminal_length = 0;
    terminal_input[0] = '\0';
}

static void handle_key(const struct input_event *event)
{
    if (event->code == KEY_LEFTSHIFT || event->code == KEY_RIGHTSHIFT) {
        shift_down = event->value != 0;
        return;
    }
    if (event->value == 0)
        return;
    if (event->code == KEY_CAPSLOCK) {
        caps_lock = !caps_lock;
        return;
    }
    if (event->code == KEY_F1) { launch_app(APP_FILES); return; }
    if (event->code == KEY_F2) { launch_app(APP_NOTES); return; }
    if (event->code == KEY_F3) { launch_app(APP_TERMINAL); return; }
    if (event->code == KEY_F4) { launch_app(APP_COMPASS); return; }
    if (event->code == KEY_F5) { launch_app(APP_SETTINGS); return; }
    if (event->code == KEY_ESC) {
        if (open_menu >= 0) open_menu = -1;
        else active_app = APP_NONE;
        return;
    }
    if (active_app == APP_SETTINGS && event->code == KEY_T) {
        selected_theme = !selected_theme;
        return;
    }
    if (active_app == APP_SETTINGS && event->code == KEY_W) {
        selected_wallpaper = (selected_wallpaper + 1) % 3;
        return;
    }
    if (event->code == KEY_BACKSPACE) {
        if (active_app == APP_NOTES && note_length > 0) {
            note_text[--note_length] = '\0';
        } else if (active_app == APP_TERMINAL && terminal_length > 0) {
            terminal_input[--terminal_length] = '\0';
        }
        return;
    }
    if (event->code == KEY_ENTER && active_app == APP_TERMINAL) {
        terminal_command();
        return;
    }
    if (event->code == KEY_ENTER && active_app == APP_NOTES) {
        if (note_length < NOTE_CAPACITY - 1)
            note_text[note_length++] = '\n';
        return;
    }
    {
        char character = key_character(event->code);
        if (character == '\0')
            return;
        if (active_app == APP_NOTES && note_length < NOTE_CAPACITY - 1) {
            note_text[note_length++] = character;
            note_text[note_length] = '\0';
        } else if (active_app == APP_TERMINAL &&
                   terminal_length < sizeof(terminal_input) - 1) {
            terminal_input[terminal_length++] = character;
            terminal_input[terminal_length] = '\0';
        }
    }
}

static void handle_input_event(const struct input_event *event,
                              const struct input_device *device)
{
    if (event->type == EV_KEY) {
        if (event->code == BTN_LEFT) {
            if (event->value == 1) {
                mouse_down = 1;
                handle_click(mouse_x, mouse_y);
            } else if (event->value == 0) {
                mouse_down = 0;
                dragging = 0;
            }
        } else {
            handle_key(event);
        }
    } else if (event->type == EV_REL) {
        if (event->code == REL_X) mouse_x += event->value;
        if (event->code == REL_Y) mouse_y += event->value;
    } else if (event->type == EV_ABS) {
        if (event->code == ABS_X && device->absolute_x &&
            device->x_info.maximum > device->x_info.minimum) {
            mouse_x = (event->value - device->x_info.minimum) *
                      (int)(fb.width - 1) /
                      (device->x_info.maximum - device->x_info.minimum);
        }
        if (event->code == ABS_Y && device->absolute_y &&
            device->y_info.maximum > device->y_info.minimum) {
            mouse_y = (event->value - device->y_info.minimum) *
                      (int)(fb.height - 1) /
                      (device->y_info.maximum - device->y_info.minimum);
        }
    }
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_x >= (int)fb.width) mouse_x = (int)fb.width - 1;
    if (mouse_y >= (int)fb.height) mouse_y = (int)fb.height - 1;
}

static void stop_running(int signal_number)
{
    (void)signal_number;
    running = 0;
}

static void cleanup(void)
{
    size_t i;
    if (tty_fd >= 0) {
        ioctl(tty_fd, KDSETMODE, previous_tty_mode);
        close(tty_fd);
    }
    if (fb.memory != NULL)
        munmap(fb.memory, fb.memory_size);
    if (fb.fd >= 0)
        close(fb.fd);
    for (i = 0; i < input_count; i++)
        close(inputs[i].fd);
    free(canvas);
}

int main(void)
{
    struct sigaction action;
    struct pollfd poll_fds[MAX_INPUTS];
    size_t i;
    memset(&fb, 0, sizeof(fb));
    fb.fd = -1;
    for (i = 0; i < MAX_INPUTS; i++)
        inputs[i].fd = -1;
    if (open_framebuffer() < 0) {
        cleanup();
        return 1;
    }
    tty_fd = open("/dev/tty0", O_RDWR | O_CLOEXEC);
    if (tty_fd >= 0) {
        ioctl(tty_fd, KDGETMODE, &previous_tty_mode);
        if (ioctl(tty_fd, KDSETMODE, KD_GRAPHICS) < 0)
            perror("banana-desktop: switch tty to graphics mode");
    }
    mouse_x = (int)fb.width / 2;
    mouse_y = (int)fb.height / 2;
    open_input_devices();
    memset(&action, 0, sizeof(action));
    action.sa_handler = stop_running;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    draw_frame();
    flush_frame();
    while (running) {
        int ready;
        for (i = 0; i < input_count; i++) {
            poll_fds[i].fd = inputs[i].fd;
            poll_fds[i].events = POLLIN;
            poll_fds[i].revents = 0;
        }
        ready = poll(poll_fds, input_count, 250);
        if (ready < 0 && errno != EINTR) {
            perror("banana-desktop: poll input");
            break;
        }
        if (ready > 0) {
            for (i = 0; i < input_count; i++) {
                if (poll_fds[i].revents & POLLIN) {
                    struct input_event event;
                    ssize_t count;
                    while ((count = read(inputs[i].fd, &event, sizeof(event))) ==
                           (ssize_t)sizeof(event))
                        handle_input_event(&event, &inputs[i]);
                }
            }
        }
        if (dragging && mouse_down) {
            window_x = mouse_x - drag_x;
            window_y = mouse_y - drag_y;
        }
        draw_frame();
        flush_frame();
    }
    cleanup();
    return 0;
}
