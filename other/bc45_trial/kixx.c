#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#if defined(__BORLANDC__) && __BORLANDC__ < 0x0500
#include "other/bc45_compat.h"
#else
#include <windows.h>
#include <mmsystem.h>
#include <wincodec.h>
#include <stdlib.h>
#include <wchar.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#endif
#include <float.h>
#include <limits.h>
#include "font.h"
#include "sine_table.h"

enum { OPEN, SAFE, TRAIL };
enum { N = 150, RAYS = 9, START_LIVES = 3, STEP = 6, FIELD = N * STEP,
       LEFT = 24, TOP = 166, WIDTH = FIELD + 2 * LEFT, HEIGHT = TOP + FIELD + 92 };

/* Signed for off-board moves and joystick directions. */
typedef struct { short x, y; } Cell;
typedef struct { double x, y; } Point;

/* An unsigned 32-bit turn wraps naturally at 2^32. Interpolate with 8 bits. */
static int fixed_sine(unsigned int phase)
{
    unsigned int index = phase >> 22;
    int fraction = (phase >> 14) & 255;
    int start = sine_table[index];
    int end = sine_table[(index + 1) & 1023];
    return start + (end - start) * fraction / 256;
}

static double min_double(double a, double b)
{
    return a < b ? a : b;
}

static double max_double(double a, double b)
{
    return a > b ? a : b;
}

static double squared_length(double x, double y)
{
    return x * x + y * y;
}

static double vector_length(double x, double y)
{
    return sqrt(squared_length(x, y));
}

static Cell make_cell(int x, int y)
{
    Cell cell;
    cell.x = x;
    cell.y = y;
    return cell;
}

static Point make_point(double x, double y)
{
    Point point;
    point.x = x;
    point.y = y;
    return point;
}

static unsigned char board[N][N];
static Cell queue[N * N], player, anchor, trail[N * N];
/* A completed cut adds its newly claimed cells plus two endpoints. */
static POINT outline_vertices[3 * N * N];
static DWORD outline_sizes[N * N];
static int outline_count, outline_points;
static Point hazard, velocity, rays[RAYS][2];
static Point ray_pivot[RAYS];
static double ray_heading[RAYS], bounce_flex, hazard_scale;
static int trail_length, claimed, lives, level, ticks, sector_clear, respawn;
enum { MAX_SCORE = 99999 };
static int score;
static double cursor_step_ms;
static double next_cursor_step, cursor_started, next_game_tick;
static Point cursor_origin;
static const double board_scale = (double)N / 61;
static BOOL paused, finished, active;
static BOOL terrain_dirty;
static const char game_title[] = "Kixx by Minek/Codex, 2026";
static UINT joystick = UINT_MAX;
static JOYCAPSA caps;
static DWORD last_buttons, next_scan;
static int key_x, key_y;

static IWICImagingFactory *image_factory;
static WCHAR image_directory[MAX_PATH], image_name[MAX_PATH];
static WCHAR (*image_names)[MAX_PATH];
static size_t image_count, image_next;
static HDC image_dc;
static HBITMAP image_bitmap, preview_bitmap;
static int preview_width, preview_height;
enum { PREVIEW_MS = 2000 };
static DWORD preview_started;
static BOOL preview_pending;
static HGDIOBJ image_old_bitmap;

static BOOL preview_active(void)
{
    return preview_pending && GetTickCount() - preview_started < PREVIEW_MS;
}

static void clear_image(void)
{
    preview_pending = FALSE;
    if (preview_bitmap) DeleteObject(preview_bitmap);
    preview_bitmap = NULL;
    if (!image_dc) return;
    SelectObject(image_dc, image_old_bitmap);
    DeleteObject(image_bitmap);
    DeleteDC(image_dc);
    image_dc = NULL;
}

static HBITMAP scale_image(IWICBitmapSource *source, int width, int height)
{
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *converter = NULL;
    HBITMAP bitmap = NULL;
    HRESULT result = IWICImagingFactory_CreateBitmapScaler(image_factory, &scaler);
    if (SUCCEEDED(result)) result = IWICBitmapScaler_Initialize(
        scaler, source, width, height, WICBitmapInterpolationModeFant);
    if (SUCCEEDED(result)) result = IWICImagingFactory_CreateFormatConverter(image_factory, &converter);
    if (SUCCEEDED(result)) result = IWICFormatConverter_Initialize(
        converter, (IWICBitmapSource *)scaler, &GUID_WICPixelFormat32bppBGR,
        WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom);

    if (SUCCEEDED(result)) {
        void *pixels = NULL;
        BITMAPINFO info = {0};
        info.bmiHeader.biSize = sizeof info.bmiHeader;
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
        if (bitmap && FAILED(IWICFormatConverter_CopyPixels(
                converter, NULL, width * 4, width * height * 4, (BYTE *)pixels))) {
            DeleteObject(bitmap);
            bitmap = NULL;
        }
    }

    if (converter) IWICFormatConverter_Release(converter);
    if (scaler) IWICBitmapScaler_Release(scaler);
    return bitmap;
}

static BOOL load_image(const WCHAR *path)
{
    UINT w = 0, h = 0;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapClipper *clipper = NULL;
    HRESULT result = IWICImagingFactory_CreateDecoderFromFilename(
        image_factory, path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(result)) result = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    if (SUCCEEDED(result)) result = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
    if (!w || !h || w > INT_MAX || h > INT_MAX) result = E_FAIL;
    if (SUCCEEDED(result)) {
        int side = (int)(w < h ? w : h);
        WICRect crop;
        crop.X = (int)(w / 2) - side / 2;
        crop.Y = (int)(h / 2) - side / 2;
        crop.Width = crop.Height = side;
        result = IWICImagingFactory_CreateBitmapClipper(image_factory, &clipper);
        if (SUCCEEDED(result)) result = IWICBitmapClipper_Initialize(
            clipper, (IWICBitmapSource *)frame, &crop);
    }
    if (SUCCEEDED(result)) {
        HBITMAP bitmap = scale_image((IWICBitmapSource *)clipper, FIELD, FIELD);
        if (bitmap) {
            image_dc = CreateCompatibleDC(NULL);
            if (image_dc) {
                double fit;
                image_bitmap = bitmap;
                image_old_bitmap = SelectObject(image_dc, bitmap);
                fit = (double)FIELD / (w > h ? w : h);
                preview_width = (int)max_double(1, floor(w * fit + 0.5));
                preview_height = (int)max_double(1, floor(h * fit + 0.5));
                preview_bitmap = scale_image((IWICBitmapSource *)frame, preview_width, preview_height);
            } else {
                DeleteObject(bitmap);
            }
        }
    }

    if (clipper) IWICBitmapClipper_Release(clipper);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    return image_dc != NULL;
}

static BOOL image_extension(const WCHAR *name)
{
    const WCHAR *ext = wcsrchr(name, L'.');
    return ext && (!lstrcmpiW(ext, L".png") || !lstrcmpiW(ext, L".jpg") ||
                   !lstrcmpiW(ext, L".jpeg") || !lstrcmpiW(ext, L".bmp"));
}

static BOOL image_path(WCHAR path[MAX_PATH], const WCHAR *name)
{
    size_t directory_length = wcslen(image_directory);
    if (directory_length + wcslen(name) >= MAX_PATH) return FALSE;
    wcscpy(path, image_directory);
    wcscpy(path + directory_length, name);
    return TRUE;
}

static void load_image_list(void)
{
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW item;
    HANDLE files;
    WCHAR (*names)[MAX_PATH];
    size_t count, capacity;
    size_t i;
    if (!image_factory) return;
    free(image_names);
    image_names = NULL;
    image_count = image_next = 0;
    if (!image_path(pattern, L"*")) return;
    files = FindFirstFileW(pattern, &item);
    if (files == INVALID_HANDLE_VALUE) return;
    names = NULL;
    count = 0;
    capacity = 0;
    do {
        if ((item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !image_extension(item.cFileName))
            continue;
        if (count == capacity) {
            size_t larger = capacity ? capacity * 2 : 16;
            void *memory = realloc(names, larger * sizeof *names);
            if (!memory) break;
            names = (WCHAR (*)[MAX_PATH])memory;
            capacity = larger;
        }
        wcscpy(names[count++], item.cFileName);
    } while (FindNextFileW(files, &item));
    FindClose(files);

    /* Fisher-Yates: every image gets one slot in this game's rotation. */
    for (i = count; i > 1; i--) {
        size_t j = (size_t)(rand() / (RAND_MAX + 1.0) * i);
        WCHAR temp[MAX_PATH];
        wcscpy(temp, names[i - 1]);
        wcscpy(names[i - 1], names[j]);
        wcscpy(names[j], temp);
    }
    image_names = names;
    image_count = count;
}

static void next_image(void)
{
    size_t i;
    clear_image();
    image_name[0] = L'\0';
    for (i = 0; i < image_count; i++) {
        WCHAR path[MAX_PATH];
        const WCHAR *name = image_names[image_next];
        image_next = (image_next + 1) % image_count;
        if (image_path(path, name) && load_image(path)) {
            wcscpy(image_name, name);
            return;
        }
    }
}

static BOOL init_images(void)
{
    WCHAR *file;
    LARGE_INTEGER seed = {0};
    DWORD length = GetModuleFileNameW(NULL, image_directory, MAX_PATH);
    if (!length || length >= MAX_PATH) return FALSE;
    file = wcsrchr(image_directory, L'\\');
    if (!file || MAX_PATH - (file - image_directory) < 9) return FALSE;
    wcscpy(file + 1, L"images\\");
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) return FALSE;
    QueryPerformanceCounter(&seed);
    srand(seed.LowPart ^ GetTickCount() ^ GetCurrentProcessId());
    CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                     &IID_IWICImagingFactory, (void **)&image_factory);
    return TRUE;
}

static void close_images(void)
{
    clear_image();
    free(image_names);
    image_names = NULL;
    image_count = image_next = 0;
    if (image_factory) IWICImagingFactory_Release(image_factory);
    image_factory = NULL;
    CoUninitialize();
}

static BOOL inside(int x, int y)
{
    return x >= 0 && x < N && y >= 0 && y < N;
}

enum { WALL_X = 1, WALL_Y = 2 };

typedef struct { double fraction; unsigned axes; } WallHit;

static WallHit wall_hit(double fraction, unsigned axes)
{
    WallHit hit;
    hit.fraction = fraction;
    hit.axes = axes;
    return hit;
}

static BOOL blocks_trace(int x, int y, unsigned char tile)
{
    return !inside(x, y) || board[y][x] == tile;
}

static BOOL open_at(double x, double y)
{
    return !blocks_trace((int)floor(x), (int)floor(y), SAFE);
}

static WallHit trace_cells(Point origin, Point delta, unsigned char tile)
{
    /* Every trace starts on the board, where truncation gives the cell. */
    int x = (int)origin.x, y = (int)origin.y;
    int step_x = delta.x < 0 ? -1 : 1, step_y = delta.y < 0 ? -1 : 1;
    double span_x = delta.x ? fabs(1 / delta.x) : DBL_MAX;
    double span_y = delta.y ? fabs(1 / delta.y) : DBL_MAX;
    double tx = delta.x ? (x + (step_x > 0) - origin.x) / delta.x : DBL_MAX;
    double ty = delta.y ? (y + (step_y > 0) - origin.y) / delta.y : DBL_MAX;

    /* Walk the crossed cell boundaries so even a corner of a tile is detected. */
    while (tx <= 1 || ty <= 1) {
        if (tx + 1e-9 < ty) {
            x += step_x;
            if (blocks_trace(x, y, tile)) return wall_hit(tx, WALL_X);
            tx += span_x;
        } else if (ty + 1e-9 < tx) {
            y += step_y;
            if (blocks_trace(x, y, tile)) return wall_hit(ty, WALL_Y);
            ty += span_y;
        } else {
            unsigned axes = 0;
            if (blocks_trace(x + step_x, y, tile)) axes |= WALL_X;
            if (blocks_trace(x, y + step_y, tile)) axes |= WALL_Y;
            if (axes) return wall_hit((tx < ty ? tx : ty), axes);
            x += step_x;
            y += step_y;
            if (blocks_trace(x, y, tile)) return wall_hit((tx < ty ? tx : ty), WALL_X | WALL_Y);
            tx += span_x;
            ty += span_y;
        }
    }
    return wall_hit(1, 0);
}

static WallHit trace_wall(Point origin, Point delta)
{
    return trace_cells(origin, delta, SAFE);
}

static BOOL trace_trail(Point origin, Point delta)
{
    return blocks_trace((int)origin.x, (int)origin.y, TRAIL) ||
           trace_cells(origin, delta, TRAIL).axes;
}

static Point ray_end(Point origin, double dx, double dy, unsigned *contact)
{
    WallHit hit = trace_wall(origin, make_point(dx, dy));
    double fraction = hit.fraction;
    if (hit.axes) {
        /* Leave a pixel of clearance for the rendered line. */
        fraction = max_double(0, fraction - 0.17 / vector_length(dx, dy));
        if ((hit.axes & WALL_X) && dx * velocity.x > 0) *contact |= WALL_X;
        if ((hit.axes & WALL_Y) && dy * velocity.y > 0) *contact |= WALL_Y;
    }
    return make_point(origin.x + dx * fraction, origin.y + dy * fraction);
}

/* Bound the entire moving segment before tracing its individual samples.
   The margin covers trace_cells' 1e-9 time tolerance across the board. */
static BOOL wall_near_segment(Point from, Point to, Point delta)
{
    const double margin = 1e-6;
    int x0 = (int)(min_double(from.x, to.x) + min_double(0, delta.x) - margin);
    int x1 = (int)(max_double(from.x, to.x) + max_double(0, delta.x) + margin);
    int y0 = (int)(min_double(from.y, to.y) + min_double(0, delta.y) - margin);
    int y1 = (int)(max_double(from.y, to.y) + max_double(0, delta.y) + margin);
    int y;
    if (!inside(x0, y0) || !inside(x1, y1)) return TRUE;
    for (y = y0; y <= y1; y++)
        if (memchr(&board[y][x0], SAFE, (size_t)(x1 - x0 + 1))) return TRUE;
    return FALSE;
}

static WallHit sweep_hazard(Point delta)
{
    WallHit first;
    int i;
    first = trace_wall(hazard, delta);
    for (i = 0; i < RAYS; i++) {
        int end;
        Point pivot = ray_pivot[i];
        for (end = 0; end < 2; end++) {
            int step;
            int samples;
            double dx, dy;
            Point tip = rays[i][end];
            if (!wall_near_segment(pivot, tip, delta)) continue;
            dx = tip.x - pivot.x;
            dy = tip.y - pivot.y;
            samples = (int)ceil(vector_length(dx, dy) * 8);
            for (step = 0; step <= samples; step++) {
                double t = samples ? (double)step / samples : 0;
                Point point = make_point(pivot.x + dx * t, pivot.y + dy * t);
                WallHit hit = trace_wall(point, delta);
                if (!hit.axes) continue;
                if (hit.fraction < first.fraction - 1e-9) first = hit;
                else if (hit.fraction <= first.fraction + 1e-9) first.axes |= hit.axes;
            }
        }
    }
    return first;
}

static unsigned update_rays(void)
{
    int i;
    unsigned contact = 0;
    const double scale = 1.5 * board_scale * hazard_scale;
    for (i = 0; i < RAYS; i++) {
        double phase = ticks * 0.24 - i * 0.55;
        double wave = sin(phase);
        double ripple = 0.38 * wave + 0.13 * sin(phase * 2.1);
        double spread = (i - (RAYS - 1) / 2.0) * 0.15;
        double heading = ray_heading[i];
        double reach = scale * (1.5 + 0.24 * i);
        double forward = heading + spread + ripple + bounce_flex * wave;
        double backward = heading + 3.141592653589793 - spread - ripple * 1.3;
        double offset = (i - (RAYS - 1) / 2.0) * 0.42 * board_scale * hazard_scale;
        double flex = 0.66 * board_scale * hazard_scale * wave;
        double heading_cos = cos(heading), heading_sin = sin(heading);
        Point pivot = ray_end(hazard, heading_cos * offset - heading_sin * flex,
                             heading_sin * offset + heading_cos * flex, &contact);
        ray_pivot[i] = pivot;
        rays[i][0] = ray_end(pivot, cos(forward) * reach, sin(forward) * reach, &contact);
        reach += scale * 0.65;
        rays[i][1] = ray_end(pivot, cos(backward) * reach, sin(backward) * reach, &contact);
    }
    return contact;
}

static void size_hazard_to_space(void)
{
    int i;
    double fit;
    /* Leave room for the whole moving bundle to travel between the walls. */
    enum { FULL_SIZE_SPAN = 46 };
    int x = (int)hazard.x, y = (int)hazard.y;
    int width = 1, height = 1;
    for (i = x - 1; width < FULL_SIZE_SPAN && board[y][i] != SAFE; i--) width++;
    for (i = x + 1; width < FULL_SIZE_SPAN && board[y][i] != SAFE; i++) width++;
    for (i = y - 1; height < FULL_SIZE_SPAN && board[i][x] != SAFE; i--) height++;
    for (i = y + 1; height < FULL_SIZE_SPAN && board[i][x] != SAFE; i++) height++;
    fit = (double)(width < height ? width : height) / FULL_SIZE_SPAN;
    hazard_scale = min_double(fit, hazard_scale + 0.025);
}

static double cursor_interval(int sector)
{
    /* The second speed reduction is relative to the already slower cursor. */
    const double initial_speed = 0.70 * 0.80;
    return 25.6 / (initial_speed * pow(0.98, sector - 1));
}

static double hazard_speed(int sector)
{
    return board_scale * (1.0 + 0.14 * (sector - 1));
}

static void reset_board(void)
{
    int i;
    double heading;
    memset(board, OPEN, sizeof board);
    for (i = 0; i < N; i++) {
        board[0][i] = board[N - 1][i] = SAFE;
        board[i][0] = board[i][N - 1] = SAFE;
    }
    player = anchor = make_cell(N / 2, N - 1);
    hazard = make_point(N / 2 + 0.5, N / 2 + 0.5);
    velocity = make_point(0.20, -0.14);
    bounce_flex = 0;
    hazard_scale = 1;
    heading = atan2(velocity.y, velocity.x);
    for (i = 0; i < RAYS; i++) ray_heading[i] = heading;
    trail_length = claimed = sector_clear = ticks = respawn = 0;
    cursor_step_ms = cursor_interval(level);
    next_cursor_step = cursor_started = 0;
    outline_count = outline_points = 0;
    terrain_dirty = TRUE;
    next_image();
    update_rays();
}

static void new_game(void)
{
    score = 0;
    lives = START_LIVES;
    level = 1;
    load_image_list();
    paused = finished = FALSE;
    reset_board();
}

static void lose_life(void)
{
    int i;
    for (i = 0; i < trail_length; i++)
        board[trail[i].y][trail[i].x] = OPEN;
    player = anchor;
    next_cursor_step = cursor_started = 0;
    trail_length = 0;
    respawn = 52;
    if (--lives == 0) finished = TRUE;
}

static BOOL hazard_hits_trail(void)
{
    int i;
    if (board[(int)hazard.y][(int)hazard.x] == TRAIL) return TRUE;
    for (i = 0; i < RAYS; i++) {
        int end;
        Point pivot = ray_pivot[i];
        for (end = 0; end < 2; end++) {
            Point tip = rays[i][end];
            if (trace_trail(pivot, make_point(tip.x - pivot.x, tip.y - pivot.y)))
                return TRUE;
        }
    }
    return FALSE;
}

static POINT screen_point(Point p)
{
    POINT screen;
    screen.x = LEFT + (LONG)(p.x * STEP);
    screen.y = TOP + (LONG)(p.y * STEP);
    return screen;
}

static POINT cell_center(Cell cell)
{
    POINT center;
    center.x = LEFT + cell.x * STEP + STEP / 2;
    center.y = TOP + cell.y * STEP + STEP / 2;
    return center;
}

static void save_outline(Cell closing_cell)
{
    int i;
    outline_sizes[outline_count++] = (DWORD)(trail_length + 2);
    outline_vertices[outline_points++] = cell_center(anchor);
    for (i = 0; i < trail_length; i++)
        outline_vertices[outline_points++] = cell_center(trail[i]);
    outline_vertices[outline_points++] = cell_center(closing_cell);
}

static void play_capture_click(void);

static int percent(void)
{
    return 100 * claimed / ((N - 2) * (N - 2));
}

static void claim(Cell closing_cell)
{
    int before = percent();
    static const Cell adjacent[] = {{1,0}, {-1,0}, {0,1}, {0,-1}};
    int read = 0, count = 0;
    Cell seed = make_cell((int)hazard.x, (int)hazard.y);
    /* The SAFE border stops the flood. Mark each queued cell as visited. */
    board[seed.y][seed.x] = SAFE;
    queue[count++] = seed;
    while (read < count) {
        int d;
        Cell cell = queue[read++];
        for (d = 0; d < 4; d++) {
            int x = cell.x + adjacent[d].x, y = cell.y + adjacent[d].y;
            if (board[y][x] == OPEN) {
                board[y][x] = SAFE;
                queue[count].x = x;
                queue[count].y = y;
                count++;
            }
        }
    }
    /* Only the cells reachable from the hazard stay open. */
    memset(board, SAFE, sizeof board);
    for (read = 0; read < count; read++)
        board[queue[read].y][queue[read].x] = OPEN;
    save_outline(closing_cell);
    play_capture_click();
    claimed = (N - 2) * (N - 2) - count;
    score += percent() - before;
    if (score > MAX_SCORE) score = MAX_SCORE;
    trail_length = 0;
    terrain_dirty = TRUE;
    size_hazard_to_space();
    update_rays();
}

static int claim_target(void)
{
    return level < 16 ? 79 + level : 95;
}

static BOOL territory_edge(Cell cell)
{
    int dy;
    if (board[cell.y][cell.x] != SAFE) return FALSE;
    /* Diagonal contact keeps the two sides of a square corner connected. */
    for (dy = -1; dy <= 1; dy++) {
        int dx;
        for (dx = -1; dx <= 1; dx++) {
            int x = cell.x + dx, y = cell.y + dy;
            if (inside(x, y) && board[y][x] == OPEN) return TRUE;
        }
    }
    return FALSE;
}

static Cell nearest_edge(Cell cell)
{
    Cell nearest;
    int best;
    int y;
    if (territory_edge(cell)) return cell;
    nearest = cell;
    best = 2 * N;
    for (y = 0; y < N; y++) {
        int x;
        for (x = 0; x < N; x++) {
            int distance = abs(x - cell.x) + abs(y - cell.y);
            if (distance < best && territory_edge(make_cell(x, y))) {
                best = distance;
                nearest = make_cell(x, y);
            }
        }
    }
    return nearest;
}

static void move_player(int dx, int dy)
{
    Cell next;
    unsigned char tile;
    if (percent() >= claim_target()) {
        level++;
        reset_board();
        return;
    }
    next = make_cell(player.x + dx, player.y + dy);
    if (!inside(next.x, next.y)) return;
    tile = board[next.y][next.x];
    if (tile == TRAIL || (tile == SAFE && !trail_length && !territory_edge(next)))
        return;
    if (tile == OPEN) {
        if (!trail_length) anchor = player;
        trail[trail_length++] = next;
        board[next.y][next.x] = TRAIL;
        if (hazard_hits_trail()) {
            lose_life();
            return;
        }
    } else if (trail_length) {
        if (trail_length == 1 && next.x == anchor.x && next.y == anchor.y) {
            board[trail[0].y][trail[0].x] = OPEN;
            trail_length = 0;
        } else {
            claim(next);
            if (percent() < claim_target()) next = nearest_edge(next);
        }
    }
    player = next;
}

static void move_hazard(void)
{
    double direction;
    int i;
    unsigned flex_contact;
    double angle = 0.027 * sin(ticks * 0.039) + 0.022 * cos(ticks * 0.071);
    double vx = velocity.x * cos(angle) - velocity.y * sin(angle);
    double vy = velocity.x * sin(angle) + velocity.y * cos(angle);
    double speed = hazard_speed(level);
    Point delta = make_point(speed * vx, speed * vy);
    WallHit hit = sweep_hazard(delta);
    double travel = hit.axes ? max_double(0, hit.fraction - 1e-5) : 1;
    Point advance = make_point(delta.x * travel, delta.y * travel);
    BOOL crossed_trail = trail_length && trace_trail(hazard, advance);
    hazard.x += advance.x;
    hazard.y += advance.y;
    velocity = make_point((hit.axes & WALL_X) ? -vx : vx,
                          (hit.axes & WALL_Y) ? -vy : vy);
    bounce_flex = hit.axes ? 0.70 : bounce_flex * 0.87;
    direction = atan2(velocity.y, velocity.x);
    for (i = 0; i < RAYS; i++) {
        double turn = direction - ray_heading[i];
        turn = atan2(sin(turn), cos(turn));
        ray_heading[i] += turn * (0.65 - i * 0.068);
    }
    size_hazard_to_space();
    flex_contact = update_rays();
    if (!hit.axes && flex_contact) {
        if (flex_contact & WALL_X) velocity.x = -velocity.x;
        if (flex_contact & WALL_Y) velocity.y = -velocity.y;
        bounce_flex = 0.70;
    }
    if (trail_length && (crossed_trail || hazard_hits_trail())) lose_life();
}

static BOOL poll_joystick(JOYINFOEX *state)
{
    UINT i;
    ZeroMemory(state, sizeof *state);
    state->dwSize = sizeof *state;
    state->dwFlags = JOY_RETURNX | JOY_RETURNY | JOY_RETURNBUTTONS | JOY_RETURNPOV;
    if (joystick != UINT_MAX && joyGetPosEx(joystick, state) == JOYERR_NOERROR) return TRUE;
    joystick = UINT_MAX;
    if ((LONG)(GetTickCount() - next_scan) < 0 && next_scan != 0) return FALSE;
    next_scan = GetTickCount() + 1000;
    for (i = 0; i < joyGetNumDevs(); i++) {
        if (joyGetDevCapsA(i, &caps, sizeof caps) == JOYERR_NOERROR &&
            joyGetPosEx(i, state) == JOYERR_NOERROR) {
            joystick = i;
            last_buttons = state->dwButtons;
            return TRUE;
        }
    }
    return FALSE;
}

static int axis(DWORD value, UINT low, UINT high)
{
    if (high <= low) return 0;
    return (int)(200.0 * ((double)value - low) / (high - low) - 100.0);
}

static void joystick_input(int *dx, int *dy)
{
    DWORD pressed;
    int x;
    int y;
    JOYINFOEX state;
    if (!poll_joystick(&state)) return;
    pressed = state.dwButtons & ~last_buttons;
    last_buttons = state.dwButtons;
    if (pressed & JOY_BUTTON1) {
        if (finished) new_game();
        else paused = !paused;
    }
    if (*dx || *dy) return;
    if ((caps.wCaps & JOYCAPS_HASPOV) && state.dwPOV < 36000) {
        static const Cell directions[] = {{0,-1}, {1,0}, {0,1}, {-1,0}};
        unsigned direction = ((state.dwPOV + 4500) / 9000) % 4;
        *dx = directions[direction].x;
        *dy = directions[direction].y;
        return;
    }
    x = axis(state.dwXpos, caps.wXmin, caps.wXmax);
    y = axis(state.dwYpos, caps.wYmin, caps.wYmax);
    if (abs(x) > 33 || abs(y) > 33) {
        if (abs(x) >= abs(y)) *dx = x < 0 ? -1 : 1;
        else *dy = y < 0 ? -1 : 1;
    }
}

enum { AUDIO_RATE = 22050, AUDIO_FRAMES = 441, AUDIO_BUFFERS = 3,
       CLICK_FRAMES = AUDIO_FRAMES * 4 };

enum { SWIRL_GAIN_ONE = 1 << 25, SINE_ONE = 32768 };
#define PHASE_PER_HZ (4294967296.0 / AUDIO_RATE)

typedef struct {
    unsigned int phase, overtone, swirl;
    int phase_step, gain;
} SwirlSound;

static HWAVEOUT sound_device;
static WAVEHDR sound_headers[AUDIO_BUFFERS];
static short sound_samples[AUDIO_BUFFERS][AUDIO_FRAMES];
static int sound_prepared, sound_next;
static SwirlSound sound;

static short capture_click[CLICK_FRAMES];
static int click_position = CLICK_FRAMES;

static void play_capture_click(void)
{
    click_position = 0;
}

static void make_capture_click(void)
{
    int i;
    const double turn = 6.283185307179586;
    unsigned int noise = 0x6f3a17d9u;
    double previous = 0;
    for (i = 0; i < CLICK_FRAMES; i++) {
        double white;
        double edge;
        double t;
        double slide;
        double snap;
        noise = noise * 1664525u + 1013904223u;
        white = (noise >> 16) / 32768.0 - 1;
        edge = white - previous;
        previous = white;
        t = (double)i / AUDIO_RATE;

        /* A light scrape followed by a firmer metallic snap. */
        slide = exp(-115 * t) *
            (0.087 * edge + 0.055 * sin(turn * 850 * t) + 0.032 * sin(turn * 1930 * t));
        snap = 0;
        if (t >= 0.031) {
            double age = t - 0.031;
            snap = exp(-205 * age) *
                (0.12 * edge + 0.065 * sin(turn * 620 * age) +
                 0.045 * sin(turn * 2270 * age));
        }
        capture_click[i] = (short)(32767 * (slide + snap));
    }
}

static void mix_capture_click(short *samples)
{
    int i;
    for (i = 0; i < AUDIO_FRAMES && click_position < CLICK_FRAMES; i++)
        samples[i] += capture_click[click_position++];
}

static double squared_distance_to_segment(Point p, Point a, Point b)
{
    double dx = b.x - a.x, dy = b.y - a.y;
    double length_squared = squared_length(dx, dy);
    double along = length_squared ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / length_squared : 0;
    along = min_double(1, max_double(0, along));
    return squared_length(p.x - a.x - along * dx, p.y - a.y - along * dy);
}

static double hazard_nearness(void)
{
    int i;
    Point cursor = make_point(player.x + 0.5, player.y + 0.5);
    double nearest = squared_length(cursor.x - hazard.x, cursor.y - hazard.y);
    for (i = 0; i < RAYS; i++) {
        int end;
        for (end = 0; end < 2; end++)
            nearest = min_double(nearest, squared_distance_to_segment(cursor, ray_pivot[i], rays[i][end]));
    }
    return max_double(0, 1 - sqrt(nearest) / (N * 0.55));
}

static double swirl_pitch(double nearness)
{
    return 135 + 585 * nearness * nearness;
}

/* Multiply a phase step by a Q15 factor with 32-bit products. */
static unsigned int scale_phase(int step, int factor)
{
    return (step / SINE_ONE) * factor + ((step % SINE_ONE) * factor) / SINE_ONE;
}

static void synthesize_swirl(SwirlSound *voice, short *samples, double nearness, BOOL playing)
{
    int i;
    int target_step = (int)(swirl_pitch(nearness) * PHASE_PER_HZ + 0.5);
    unsigned int swirl_step = (unsigned int)((2.2 + 2.8 * nearness) * PHASE_PER_HZ + 0.5);
    int gain = playing ? (int)((0.023 + 0.068 * nearness) * SWIRL_GAIN_ONE + 0.5) : 0;
    for (i = 0; i < AUDIO_FRAMES; i++) {
        int wobble, main_shift, high_shift, main_weight, high_weight, wave;
        voice->phase_step += (target_step - voice->phase_step) / 250;
        voice->gain += (gain - voice->gain) / 200;
        voice->swirl += swirl_step;
        wobble = fixed_sine(voice->swirl);

        /* Frequency modulation and mix weights, scaled by 32768. */
        main_shift = 3277 * wobble / SINE_ONE;             /* 0.10 */
        high_shift = 2294 * wobble / SINE_ONE;             /* 0.07 */
        voice->phase += scale_phase(voice->phase_step, SINE_ONE + main_shift);
        voice->overtone += scale_phase(voice->phase_step, 49480 - high_shift);  /* 1.51 */
        main_weight = 18350 + 3932 * wobble / SINE_ONE;    /* 0.56 + 0.12 * wobble */
        high_weight = 8192 - main_shift;                   /* 0.25 - 0.10 * wobble */
        wave = (main_weight * fixed_sine(voice->phase) +
                high_weight * fixed_sine(voice->overtone)) / SINE_ONE;
        samples[i] = (short)(wave * (voice->gain / 1024) / SINE_ONE);
    }
}

static void close_audio(void)
{
    int i;
    if (!sound_device) return;
    waveOutReset(sound_device);
    for (i = 0; i < sound_prepared; i++)
        waveOutUnprepareHeader(sound_device, &sound_headers[i], sizeof sound_headers[i]);
    waveOutClose(sound_device);
    sound_device = NULL;
    sound_prepared = sound_next = 0;
}

static BOOL start_audio(void)
{
    WAVEFORMATEX format = {
        WAVE_FORMAT_PCM, 1, AUDIO_RATE, AUDIO_RATE * sizeof(short), sizeof(short), 16, 0
    };
    int i;
    make_capture_click();
    if (waveOutOpen(&sound_device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        sound_device = NULL;
        return FALSE;
    }
    for (i = 0; i < AUDIO_BUFFERS; i++) {
        memset(&sound_headers[i], 0, sizeof sound_headers[i]);
        sound_headers[i].lpData = (LPSTR)sound_samples[i];
        sound_headers[i].dwBufferLength = sizeof sound_samples[i];
        if (waveOutPrepareHeader(sound_device, &sound_headers[i], sizeof sound_headers[i]) != MMSYSERR_NOERROR) {
            close_audio();
            return FALSE;
        }
        sound_prepared++;
    }
    return TRUE;
}

static void service_audio(BOOL playing)
{
    double nearness;
    int i;
    if (!sound_device || (sound_headers[sound_next].dwFlags & WHDR_INQUEUE)) return;
    nearness = playing ? hazard_nearness() : 0;
    for (i = 0; i < AUDIO_BUFFERS; i++) {
        WAVEHDR *header = &sound_headers[sound_next];
        if (header->dwFlags & WHDR_INQUEUE) break;
        synthesize_swirl(&sound, sound_samples[sound_next], nearness, playing);
        mix_capture_click(sound_samples[sound_next]);
        if (waveOutWrite(sound_device, header, sizeof *header) != MMSYSERR_NOERROR) {
            close_audio();
            return;
        }
        sound_next = (sound_next + 1) % AUDIO_BUFFERS;
    }
}

static double clock_ms(void)
{
    LARGE_INTEGER counter;
    static double units;
    if (!units) {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        units = 1000.0 / frequency.QuadPart;
    }
    QueryPerformanceCounter(&counter);
    return counter.QuadPart * units;
}

static Point visible_cursor(double now)
{
    Point position = make_point(player.x + 0.5, player.y + 0.5);
    double portion = (now - cursor_started) / cursor_step_ms;
    if (cursor_started && portion < 1) {
        position.x = cursor_origin.x + (position.x - cursor_origin.x) * portion;
        position.y = cursor_origin.y + (position.y - cursor_origin.y) * portion;
    }
    return position;
}

static void tick(void)
{
    if (paused || finished || preview_active()) return;
    if (respawn > 0) {
        respawn--;
        return;
    }
    if (percent() >= claim_target()) {
        if (++sector_clear >= 62) move_player(0, 0);
        return;
    }
    ticks++;
    move_hazard();
}

static void update_cursor(double now, int dx, int dy)
{
    Point from;
    Cell old;
    int previous_claimed;
    if ((!dx && !dy) || paused || finished || respawn || preview_active() ||
        percent() >= claim_target()) {
        next_cursor_step = 0;
        return;
    }
    if (now < next_cursor_step) return;

    from = visible_cursor(now);
    old = player;
    previous_claimed = claimed;
    /* Keep the held-input cadence independent of the Windows timer's delivery jitter. */
    next_cursor_step = next_cursor_step > now - cursor_step_ms
        ? next_cursor_step + cursor_step_ms : now + cursor_step_ms;
    move_player(dx, dy);
    if (respawn || claimed != previous_claimed) {
        cursor_started = 0;
    } else if (old.x != player.x || old.y != player.y) {
        if (dx) from.y = old.y + 0.5;
        else from.x = old.x + 0.5;
        cursor_origin = from;
        cursor_started = now;
    } else {
        next_cursor_step = 0;
    }
}

static void fill(HDC dc, int x, int y, int width, int height, COLORREF color)
{
    RECT rect;
    rect.left = x;
    rect.top = y;
    rect.right = x + width;
    rect.bottom = y + height;
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, (HBRUSH)GetStockObject(DC_BRUSH));
}

typedef struct {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ previous;
    int width, height;
} DrawBuffer;

static DrawBuffer terrain_buffer, canvas_buffer, window_buffer;

static void release_buffer(DrawBuffer *buffer)
{
    if (!buffer->dc) return;
    SelectObject(buffer->dc, buffer->previous);
    DeleteObject(buffer->bitmap);
    DeleteDC(buffer->dc);
    memset(buffer, 0, sizeof *buffer);
}

static BOOL prepare_buffer(DrawBuffer *buffer, HDC reference, int width, int height)
{
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ original;
    if (buffer->width == width && buffer->height == height) return TRUE;
    dc = CreateCompatibleDC(reference);
    if (!dc) return FALSE;
    bitmap = CreateCompatibleBitmap(reference, width, height);
    if (!bitmap) {
        DeleteDC(dc);
        return FALSE;
    }
    original = SelectObject(dc, bitmap);
    if (!original) {
        DeleteObject(bitmap);
        DeleteDC(dc);
        return FALSE;
    }
    release_buffer(buffer);
    buffer->dc = dc;
    buffer->bitmap = bitmap;
    buffer->previous = original;
    buffer->width = width;
    buffer->height = height;
    return TRUE;
}

static unsigned glyph_index(unsigned char ch)
{
    if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
    if (ch >= 'A' && ch <= 'Z') return ch - 'A' + 1;
    if (ch == '@') return 0;
    if (ch >= ' ' && ch <= '?') return ch;
    return '?';
}

static int text_width(const char *text, int scale)
{
    return (int)strlen(text) * 8 * scale;
}

static void draw_glyph(HDC dc, int x, int y, int scale, COLORREF color, unsigned char ch)
{
    int row;
    const unsigned char *glyph = FONT64[glyph_index(ch)];
    for (row = 0; row < 8; row++) {
        int col = 0;
        while (col < 8) {
            int start;
            while (col < 8 && !(glyph[row] & (0x80u >> col))) col++;
            start = col;
            while (col < 8 && (glyph[row] & (0x80u >> col))) col++;
            if (col > start)
                fill(dc, x + start * scale, y + row * scale, (col - start) * scale, scale, color);
        }
    }
}

static void label(HDC dc, int x, int y, int scale, COLORREF color, const char *text)
{
    for (; *text; text++, x += 8 * scale)
        draw_glyph(dc, x, y, scale, color, (unsigned char)*text);
}

static void centered_label(HDC dc, int center, int y, int scale, COLORREF color, const char *text)
{
    label(dc, center - text_width(text, scale) / 2, y, scale, color, text);
}

static void draw_stat(HDC dc, int x, int width, COLORREF accent, const char *name, const char *value)
{
    int scale;
    fill(dc, x, 85, width, 62, RGB(27,38,67));
    fill(dc, x, 85, width, 3, accent);
    centered_label(dc, x + width / 2, 94, 2, accent, name);
    scale = width / text_width(value, 1);
    if (scale > 4) scale = 4;
    centered_label(dc, x + width / 2, 113, scale, RGB(246,249,255), value);
}

static void draw_header(HDC dc)
{
    int i;
    char number[24];
    int panel_width;
    static const COLORREF logo_colors[] = {
        RGB(97,242,227), RGB(255,216,113), RGB(255,127,183), RGB(160,153,255)
    };
    static const char logo[] = "KIXX";
    const int scale = 7;
    int x = (WIDTH - text_width(logo, scale)) / 2;
    fill(dc, LEFT, 16, FIELD, 58, RGB(20,29,53));
    fill(dc, LEFT + 206, 46, 128, 2, RGB(44,132,164));
    fill(dc, WIDTH - LEFT - 334, 46, 128, 2, RGB(121,78,170));
    label(dc, LEFT + 10, 29, 1, RGB(148,176,211), game_title);
    label(dc, x + 4, 25, scale, RGB(65,42,111), logo);
    for (i = 0; logo[i]; i++)
        draw_glyph(dc, x + i * 8 * scale, 20, scale, logo_colors[i], logo[i]);

    panel_width = (FIELD - 24) / 3;
    snprintf(number, sizeof number, "%02d", level);
    draw_stat(dc, LEFT, panel_width, logo_colors[0], "Sector", number);
    snprintf(number, sizeof number, "%d", lives);
    draw_stat(dc, LEFT + panel_width + 12, panel_width, logo_colors[2], "Lives", number);
    snprintf(number, sizeof number, "%d", score);
    draw_stat(dc, LEFT + 2 * (panel_width + 12), panel_width, logo_colors[1], "Score", number);
}

static void draw_outlines(HDC dc)
{
    HPEN pen = CreatePen(PS_SOLID, 2, RGB(109,190,255));
    HGDIOBJ old = SelectObject(dc, pen);
    POINT border[5];
    border[0] = cell_center(make_cell(0, 0));
    border[1] = cell_center(make_cell(N - 1, 0));
    border[2] = cell_center(make_cell(N - 1, N - 1));
    border[3] = cell_center(make_cell(0, N - 1));
    border[4] = border[0];
    Polyline(dc, border, 5);
    if (outline_count) PolyPolyline(dc, outline_vertices, outline_sizes, outline_count);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void draw_trail(HDC dc, POINT tip)
{
    HPEN pen;
    HGDIOBJ old;
    POINT start;
    int i;
    if (!trail_length) return;
    pen = CreatePen(PS_SOLID, 2, RGB(98,243,213));
    old = SelectObject(dc, pen);
    start = cell_center(anchor);
    MoveToEx(dc, start.x, start.y, NULL);
    for (i = 0; i < trail_length; i++) {
        POINT p = i == trail_length - 1 ? tip : cell_center(trail[i]);
        LineTo(dc, p.x, p.y);
    }
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void ribbon(HDC dc)
{
    int i;
    HGDIOBJ old = SelectObject(dc, GetStockObject(DC_PEN));
    for (i = RAYS - 1; i >= 0; i--) {
        POINT points[3];
        points[0] = screen_point(rays[i][0]);
        points[1] = screen_point(ray_pivot[i]);
        points[2] = screen_point(rays[i][1]);
        SetDCPenColor(dc, RGB(255 - i * 11, 220 - i * 16, 155 + i * 7));
        Polyline(dc, points, 3);
    }
    if (hazard_scale < 0.12) {
        POINT core = screen_point(hazard);
        SetPixelV(dc, core.x, core.y, RGB(255,220,155));
    }
    SelectObject(dc, old);
}

static COLORREF territory_color(int sector)
{
    static const COLORREF colors[] = {
        RGB(20,127,144), RGB(110,64,173), RGB(36,142,89), RGB(182,89,43),
        RGB(52,102,187), RGB(168,59,117), RGB(150,124,40), RGB(41,142,151)
    };
    return colors[(sector - 1) % (sizeof colors / sizeof colors[0])];
}

static void draw_board_frame(HDC dc)
{
    fill(dc, LEFT - 4, TOP - 4, FIELD + 8, FIELD + 8, RGB(45,61,101));
    fill(dc, LEFT - 2, TOP - 2, FIELD + 4, FIELD + 4, RGB(67,123,172));
    fill(dc, LEFT, TOP, FIELD, FIELD, RGB(17,26,49));
}

static void draw_terrain(HDC dc)
{
    COLORREF claimed_color;
    int y;
    draw_board_frame(dc);
    claimed_color = territory_color(level);
    for (y = 0; y < N; y++) {
        int x = 0;
        while (x < N) {
            int start;
            while (x < N && board[y][x] != SAFE) x++;
            start = x;
            while (x < N && board[y][x] == SAFE) x++;
            if (x > start) {
                fill(dc, LEFT + start * STEP, TOP + y * STEP,
                     (x - start) * STEP, STEP, claimed_color);
                if (image_dc && y > 0 && y < N - 1) {
                    int left = start > 0 ? start : 1;
                    int right = x < N - 1 ? x : N - 1;
                    if (right > left)
                        BitBlt(dc, LEFT + left * STEP, TOP + y * STEP,
                               (right - left) * STEP, STEP, image_dc,
                               left * STEP, y * STEP, SRCCOPY);
                }
            }
        }
    }
    draw_outlines(dc);
}

static void show_terrain(HDC dc)
{
    const int size = FIELD + 8;
    if (!prepare_buffer(&terrain_buffer, dc, size, size)) {
        draw_terrain(dc);
        return;
    }
    if (terrain_dirty) {
        HDC terrain = terrain_buffer.dc;
        SetViewportOrgEx(terrain, 4 - LEFT, 4 - TOP, NULL);
        draw_terrain(terrain);
        SetViewportOrgEx(terrain, 0, 0, NULL);
        terrain_dirty = FALSE;
    }
    BitBlt(dc, LEFT - 4, TOP - 4, size, size, terrain_buffer.dc, 0, 0, SRCCOPY);
}

static void draw_panels(HDC dc)
{
    const COLORREF muted = RGB(155,186,205), aqua = RGB(98,243,213);
    const char *input;
    int footer, area, target;
    char str[128];

    fill(dc, 0, 0, WIDTH, HEIGHT, RGB(10,18,34));
    draw_header(dc);
    footer = TOP + FIELD + 12;
    area = percent();
    target = claim_target();
    snprintf(str, sizeof str, "Claimed %d%% / %d%%", area, target);
    label(dc, LEFT, footer + 4, 2, aqua, str);
    input = joystick == UINT_MAX ? "Keyboard" : "USB joystick";
    label(dc, WIDTH - LEFT - text_width(input, 2), footer + 4, 2, muted, input);
    fill(dc, LEFT, footer + 26, FIELD, 7, RGB(49,49,88));
    fill(dc, LEFT, footer + 26, FIELD * (area > target ? target : area) / target, 7, aqua);
    fill(dc, LEFT, footer + 42, FIELD, 31, RGB(24,35,62));
    centered_label(dc, WIDTH / 2, footer + 50, 2, muted,
                   "Arrows/stick move   P pause   R restart   Esc quit");
}

static void render(HDC dc)
{
    static int last_lives;
    static UINT last_joystick;
    const COLORREF ink = RGB(227,246,250), muted = RGB(155,186,205);
    BOOL preview = preview_active();

    /* The game canvas persists. Only the board and its frame animate. */
    if (dc != canvas_buffer.dc || terrain_dirty || lives != last_lives || joystick != last_joystick) {
        draw_panels(dc);
        last_lives = lives;
        last_joystick = joystick;
    }
    if (preview) {
        HGDIOBJ old;
        draw_board_frame(dc);
        old = SelectObject(image_dc, preview_bitmap);
        BitBlt(dc, LEFT + (FIELD - preview_width) / 2, TOP + (FIELD - preview_height) / 2,
               preview_width, preview_height, image_dc, 0, 0, SRCCOPY);
        SelectObject(image_dc, old);
    } else {
        POINT cursor;
        LONG px, py;
        static const POINT shape[] = {{0, -7}, {7, 0}, {0, 7}, {-7, 0}};
        POINT ship[4];
        int i;
        HGDIOBJ old;
        show_terrain(dc);
        cursor = screen_point(visible_cursor(clock_ms()));
        draw_trail(dc, cursor);
        ribbon(dc);
        px = cursor.x;
        py = cursor.y;
        for (i = 0; i < 4; i++) {
            ship[i].x = px + shape[i].x;
            ship[i].y = py + shape[i].y;
        }
        old = SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, RGB(245,255,255));
        Polygon(dc, ship, 4);
        SelectObject(dc, old);
    }

    if (!preview && (paused || finished || respawn || percent() >= claim_target())) {
        const char *heading = finished ? "Game over" : paused ? "Paused" : respawn ? "Life lost" : "Sector clear";
        const char *hint = finished ? "Button 1 or R to play again" :
                           paused ? "Enter, P, Space, or Button 1 to resume" : respawn ? "Returning to the edge" : "Next sector";
        int y = TOP + FIELD/2 - 48;
        fill(dc, LEFT+132, y, FIELD-264, 96, RGB(10,18,34));
        fill(dc, LEFT+132, y, FIELD-264, 3, RGB(255,127,183));
        centered_label(dc, WIDTH / 2, y + 14, 4, ink, heading);
        centered_label(dc, WIDTH / 2, y + 62, 2, muted, hint);
    }
}

static void paint(HWND hwnd)
{
    int w, h;
    PAINTSTRUCT ps;
    RECT rect;
    HDC screen = BeginPaint(hwnd, &ps);
    GetClientRect(hwnd, &rect);
    w = rect.right;
    h = rect.bottom;
    if (w > 0 && h > 0 && prepare_buffer(&canvas_buffer, screen, WIDTH, HEIGHT)) {
        HDC canvas = canvas_buffer.dc;
        render(canvas);
        if (w == WIDTH && h == HEIGHT) {
            BitBlt(screen, 0, 0, w, h, canvas, 0, 0, SRCCOPY);
        } else {
            BOOL buffered;
            HDC target;
            int fit_w = h * WIDTH / HEIGHT;
            int fit_h = w * HEIGHT / WIDTH;
            if (fit_w > w) fit_w = w;
            if (fit_h > h) fit_h = h;
            buffered = prepare_buffer(&window_buffer, screen, w, h);
            target = buffered ? window_buffer.dc : screen;
            fill(target, 0, 0, w, h, RGB(10,18,34));
            /* Keep the bitmap type crisp and leave time for input at large window sizes. */
            SetStretchBltMode(target, COLORONCOLOR);
            StretchBlt(target, (w-fit_w)/2, (h-fit_h)/2, fit_w, fit_h,
                       canvas, 0, 0, WIDTH, HEIGHT, SRCCOPY);
            if (buffered) BitBlt(screen, 0, 0, w, h, target, 0, 0, SRCCOPY);
        }
    }
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ACTIVATE:
        active = LOWORD(wp) != WA_INACTIVE;
        next_game_tick = next_cursor_step = cursor_started = 0;
        if (!active) {
            key_x = key_y = 0;
            if (!finished) paused = TRUE;
        } else {
            JOYINFOEX state;
            if (poll_joystick(&state)) last_buttons = state.dwButtons;
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(hwnd); return 0;
    case WM_TIMER: {
        double now;
        BOOL animating;
        int old_ticks = ticks, old_level = level;
        BOOL old_paused = paused, old_finished = finished, old_respawn = respawn != 0;
        UINT old_joystick = joystick;
        BOOL preview_expired = preview_pending && !preview_active();
        if (preview_expired) preview_pending = FALSE;
        now = clock_ms();
        animating = cursor_started != 0;
        if (active) {
            int dx = key_x, dy = key_x ? 0 : key_y;
            joystick_input(&dx, &dy);
            if (!next_game_tick || now - next_game_tick > 64) next_game_tick = now;
            while (now >= next_game_tick) {
                next_game_tick += 16;
                tick();
            }
            update_cursor(now, dx, dy);
        }
        if (now - cursor_started >= cursor_step_ms) cursor_started = 0;
        service_audio(active && !paused && !finished && !respawn &&
                      !preview_active() && percent() < claim_target());
        if (old_ticks != ticks || old_level != level || old_paused != paused ||
            old_finished != finished || old_respawn != (respawn != 0) ||
            old_joystick != joystick || preview_expired || animating || cursor_started)
            InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        switch (wp) {
        case VK_LEFT: key_x = -1; return 0;
        case VK_RIGHT: key_x = 1; return 0;
        case VK_UP: key_y = -1; return 0;
        case VK_DOWN: key_y = 1; return 0;
        case 'P':
            if (!(lp & (1L << 30)) && !finished) paused = !paused;
            break;
        case VK_RETURN: case VK_SPACE:
            if (!(lp & (1L << 30)) && !finished) paused = FALSE;
            break;
        case VK_ESCAPE:
            DestroyWindow(hwnd);
            return 0;
        case 'J':
            if (!(lp & (1L << 30)) && preview_bitmap) {
                preview_started = GetTickCount();
                preview_pending = TRUE;
            }
            break;
        case 'R':
            if (!(lp & (1L << 30))) new_game();
            break;
        }
        if (hwnd) InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_KEYUP:
        if ((wp == VK_LEFT && key_x < 0) || (wp == VK_RIGHT && key_x > 0)) key_x = 0;
        if ((wp == VK_UP && key_y < 0) || (wp == VK_DOWN && key_y > 0)) key_y = 0;
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static BOOL pocket_motion_test(int width, int height, int sector)
{
    int y;
    int x;
    double min_x, max_x, min_y, max_y;
    int i;
    new_game();
    memset(board, SAFE, sizeof board);
    for (y = 50; y < 50 + height; y++)
        for (x = 50; x < 50 + width; x++)
            board[y][x] = OPEN;
    level = sector;
    hazard = make_point(50.5, 50.5);
    size_hazard_to_space();
    update_rays();
    if (hazard_scale >= 0.8) return FALSE;

    min_x = hazard.x;
    max_x = hazard.x;
    min_y = hazard.y;
    max_y = hazard.y;
    for (i = 0; i < 600; i++) {
        ticks++;
        move_hazard();
        if (!open_at(hazard.x, hazard.y)) return FALSE;
        min_x = min_double(min_x, hazard.x);
        max_x = max_double(max_x, hazard.x);
        min_y = min_double(min_y, hazard.y);
        max_y = max_double(max_y, hazard.y);
    }
    return max_x - min_x >= width * 0.52 && max_y - min_y >= height * 0.52;
}

static int selftest(void)
{
    double distant;
    double close;
    SwirlSound voice = {0};
    short samples[AUDIO_FRAMES];
    int i;
    int buffer;
    const WPARAM resume_keys[] = {VK_RETURN, 'P', VK_SPACE};
    Point tip;
    Point pivot;
    HDC screen;
    HDC canvas;
    HBITMAP bitmap;
    BOOL visible;
    WallHit through_brick;
    int y;
    int x;
    Cell edge;
    Cell start;
    int sector;
    static const int expected[] = {80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 95};
    int playable_area;
    int frame;
    new_game();
    distant = hazard_nearness();
    player = make_cell((int)hazard.x, (int)hazard.y);
    close = hazard_nearness();
    synthesize_swirl(&voice, samples, close, TRUE);
    if (close <= distant || swirl_pitch(close) <= swirl_pitch(distant) ||
        voice.phase_step < (int)(500 * PHASE_PER_HZ) || voice.gain <= 0) return 35;
    for (i = 0; i < 8; i++) synthesize_swirl(&voice, samples, 0, FALSE);
    if (voice.gain > SWIRL_GAIN_ONE / 100000) return 36;
    make_capture_click();
    play_capture_click();
    for (buffer = 0; buffer < 4; buffer++) {
        int peak;
        int i;
        memset(samples, 0, sizeof samples);
        mix_capture_click(samples);
        peak = 0;
        for (i = 0; i < AUDIO_FRAMES; i++) {
            int magnitude = abs(samples[i]);
            if (magnitude > peak) peak = magnitude;
        }
        if ((buffer < 2 && peak < 500) || (buffer == 3 && peak > 40)) return 37;
    }
    if (click_position != CLICK_FRAMES) return 38;
    new_game();
    for (i = 0; i < 3; i++) {
        handle(NULL, WM_KEYDOWN, 'P', 0);
        if (!paused) return 32;
        handle(NULL, WM_KEYDOWN, 'P', 1L << 30);
        if (!paused) return 33;
        handle(NULL, WM_KEYDOWN, resume_keys[i], 0);
        if (paused) return 34;
    }
    if (lives != 3) return 7;
    tip = rays[RAYS - 1][1];
    pivot = ray_pivot[RAYS - 1];
    if (vector_length(tip.x - pivot.x, tip.y - pivot.y) < 6.0) return 11;
    if (vector_length(pivot.x - ray_pivot[0].x, pivot.y - ray_pivot[0].y) < 2.0) return 14;
    hazard = make_point(N * 0.75, N / 4 + 0.5);
    update_rays();
    for (i = 0; i < N-1; i++) move_player(0, -1);
    if (trail_length || board[N / 2][N / 2 - 5] != SAFE || board[N / 2][N / 2 + 5] != OPEN ||
        percent() < 50 || lives != 3) return 1;
    if (score != percent()) return 46;
    if (board[(int)hazard.y][(int)hazard.x] != OPEN) return 2;
    if (click_position != 0 || outline_count != 1 || outline_sizes[0] != N ||
        outline_vertices[0].y != cell_center(make_cell(0, N - 1)).y ||
        outline_vertices[N - 1].y != cell_center(make_cell(0, 0)).y) return 18;
    move_player(-1, 0);
    if (player.x != N / 2 || !territory_edge(player)) return 24;
    for (i = 0; i < N / 2; i++) move_player(0, 1);
    if (player.y != N / 2) return 25;
    move_player(-1, 0);
    if (player.x != N / 2) return 26;
    for (i = 0; i < N - 1 - N / 2; i++) move_player(1, 0);
    if (outline_count != 2 || outline_sizes[0] != N ||
        outline_vertices[N - 1].y != cell_center(make_cell(0, 0)).y ||
        outline_vertices[N].x != cell_center(make_cell(N / 2, 0)).x ||
        outline_vertices[outline_points - 1].x != cell_center(make_cell(N - 1, 0)).x ||
        board[N * 3 / 4][N * 3 / 4] != SAFE) return 19;
    if (score != percent()) return 47;
    screen = GetDC(NULL);
    if (!screen) return 20;
    canvas = CreateCompatibleDC(screen);
    bitmap = CreateCompatibleBitmap(screen, WIDTH, HEIGHT);
    visible = FALSE;
    if (canvas && bitmap) {
        POINT divider;
        POINT interior;
        HGDIOBJ old = SelectObject(canvas, bitmap);
        render(canvas);
        divider = cell_center(make_cell(N / 2, N * 3 / 4));
        interior = cell_center(make_cell(N * 3 / 4, N * 3 / 4));
        visible = GetPixel(canvas, divider.x, divider.y) == RGB(109,190,255) &&
                  GetPixel(canvas, interior.x, interior.y) == territory_color(level);
        SelectObject(canvas, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (canvas) DeleteDC(canvas);
    ReleaseDC(NULL, screen);
    if (!visible) return 20;
    new_game();
    hazard = make_point(N/2+0.5, N-1.5);
    update_rays();
    move_player(0, -1);
    if (lives != 2 || player.y != N-1 || board[N-2][N/2] != OPEN || outline_count) return 3;
    if (!respawn) return 8;
    new_game();
    hazard = make_point(N/2 - 2.5, N - 1.5);
    update_rays();
    ray_pivot[0] = hazard;
    rays[0][0] = make_point(N/2 + 2.5, N - 1.5);
    move_player(0, -1);
    if (lives != 2 || trail_length || !respawn) return 9;
    for (i = 0; i < 2; i++) {
        player = anchor;
        move_player(0, -1);
    }
    if (!finished || lives != 0) return 10;
    new_game();
    if (score != 0) return 48;
    score = 12;
    move_player(0, -1);
    move_player(0, 1);
    if (trail_length || claimed || board[N-2][N/2] != OPEN) return 4;
    if (score != 12) return 49;
    claimed = (N-2)*(N-2);
    for (i = 0; i < 62; i++) tick();
    if (level != 2 || claimed != 0 || territory_color(level) == territory_color(1)) return 5;
    if (score != 12) return 50;
    hazard = make_point(N - 11.0, N / 2 + 0.5);
    velocity = make_point(0.2, 0);
    memset(ray_heading, 0, sizeof ray_heading);
    update_rays();
    ray_pivot[0] = hazard;
    rays[0][0] = make_point(N - 1.10, hazard.y);
    move_hazard();
    if (velocity.x >= 0 || bounce_flex < 0.6 || hazard.x >= N - 10.5 ||
        fabs(ray_heading[0]) <= fabs(ray_heading[RAYS - 1])) return 12;

    /* A brick in the middle of a ray must bounce it even when both ends are clear. */
    new_game();
    hazard = make_point(70.5, 70.5);
    velocity = make_point(0.2, 0);
    update_rays();
    ray_pivot[0] = make_point(79.8, 65.5);
    rays[0][0] = make_point(79.8, 75.5);
    rays[0][1] = ray_pivot[0];
    board[70][80] = SAFE;
    move_hazard();
    if (velocity.x >= 0 || bounce_flex < 0.6 || hazard.x >= 71) return 15;
    through_brick = trace_wall(make_point(78.5, 70.5), make_point(4, 0));
    if (through_brick.axes != WALL_X || fabs(through_brick.fraction - 0.375) > 1e-9)
        return 16;
    for (i = 0; i < RAYS; i++) {
        int end;
        for (end = 0; end < 2; end++)
            if (!open_at(rays[i][end].x, rays[i][end].y)) return 13;
    }
    for (i = 0; i < 5000; i++) {
        int r;
        ticks++;
        move_hazard();
        if (!open_at(hazard.x, hazard.y)) return 6;
        for (r = 0; r < RAYS; r++) {
            int end;
            Point pivot = ray_pivot[r];
            for (end = 0; end < 2; end++) {
                Point tip = rays[r][end];
                if (!open_at(tip.x, tip.y) ||
                    trace_wall(pivot, make_point(tip.x - pivot.x, tip.y - pivot.y)).axes)
                    return 17;
            }
        }
    }
    new_game();
    for (y = 20; y <= 30; y++)
        for (x = 20; x <= 30; x++)
            board[y][x] = SAFE;
    edge = nearest_edge(make_cell(25, 25));
    if (!territory_edge(edge) || abs(edge.x - 25) + abs(edge.y - 25) != 5)
        return 27;
    if (!territory_edge(make_cell(20, 20))) return 28;
    new_game();
    start = player;
    update_cursor(1000, 1, 0);
    update_cursor(1016, 1, 0);
    if (player.x != start.x + 1 || visible_cursor(1016).x <= start.x + 0.5 ||
        visible_cursor(1016).x >= start.x + 1.5) return 39;
    update_cursor(1000 + cursor_step_ms - 1, 1, 0);
    if (player.x != start.x + 1) return 40;
    update_cursor(1000 + cursor_step_ms + 1, 1, 0);
    update_cursor(1000 + 2 * cursor_step_ms - 1, 1, 0);
    if (player.x != start.x + 2) return 41;
    update_cursor(1000 + 2 * cursor_step_ms + 1, 1, 0);
    if (player.x != start.x + 3) return 42;
    if (fabs(25.6 / cursor_interval(1) - 0.56) > 1e-9) return 43;
    for (sector = 2; sector <= 200; sector++) {
        if (fabs(cursor_interval(sector - 1) / cursor_interval(sector) - 0.98) > 1e-9 ||
            hazard_speed(sector) <= hazard_speed(sector - 1)) return 44;
    }
    if (!pocket_motion_test(12, 12, 1)) return 29;
    if (!pocket_motion_test(6, 6, 11)) return 30;
    if (!pocket_motion_test(3, 24, 11)) return 31;
    new_game();
    playable_area = (N - 2) * (N - 2);
    for (i = 0; i < (int)(sizeof expected / sizeof expected[0]); i++) {
        int threshold;
        int frame;
        if (claim_target() != expected[i]) return 21;
        threshold = (expected[i] * playable_area + 99) / 100;
        claimed = threshold - 1;
        move_player(0, 0);
        if (level != i + 1) return 22;
        claimed = threshold;
        for (frame = 0; frame < 62; frame++) tick();
        if (level != i + 2 || claimed != 0) return 23;
    }
    level = 200;
    claimed = (95 * playable_area + 99) / 100;
    for (frame = 0; frame < 62; frame++) tick();
    if (level != 201 || claim_target() != 95 ||
        fabs(cursor_step_ms - cursor_interval(201)) > 1e-9) return 45;

    new_game();
    score = MAX_SCORE - 1;
    hazard = make_point(N * 0.75, N / 4 + 0.5);
    update_rays();
    for (i = 0; i < N - 1; i++) move_player(0, -1);
    if (percent() <= 1 || score != MAX_SCORE) return 51;
    return 0;
}

static int image_selftest(void)
{
    WCHAR first[MAX_PATH];
    HDC screen;
    HDC canvas;
    HBITMAP bitmap;
    BOOL reveal_ok, preview_ok;
    int i;
    size_t visited;
    char first_utf8[MAX_PATH * 3];
    new_game();
    if (!image_dc || !preview_bitmap) return 1;
    wcscpy(first, image_name);
    screen = GetDC(NULL);
    if (!screen) return 2;
    canvas = CreateCompatibleDC(screen);
    bitmap = CreateCompatibleBitmap(screen, WIDTH, HEIGHT);
    reveal_ok = FALSE;
    preview_ok = FALSE;
    if (canvas && bitmap) {
        COLORREF covered;
        HGDIOBJ original_bitmap;
        COLORREF preview_center;
        DWORD before;
        int i;
        HGDIOBJ old = SelectObject(canvas, bitmap);
        POINT cell = cell_center(make_cell(N / 4, N / 4));
        COLORREF original = GetPixel(image_dc, cell.x - LEFT, cell.y - TOP);
        render(canvas);
        covered = GetPixel(canvas, cell.x, cell.y);
        original_bitmap = SelectObject(image_dc, preview_bitmap);
        preview_center = GetPixel(image_dc, preview_width / 2, preview_height / 2);
        SelectObject(image_dc, original_bitmap);
        before = GetTickCount();
        handle(NULL, WM_KEYDOWN, 'J', 0);
        preview_ok = preview_active() && preview_started - before <= GetTickCount() - before;
        tick();
        render(canvas);
        preview_ok = preview_ok && !ticks &&
            GetPixel(canvas, LEFT + (FIELD - preview_width) / 2 + preview_width / 2,
                     TOP + (FIELD - preview_height) / 2 + preview_height / 2) == preview_center;
        preview_started = GetTickCount() - PREVIEW_MS;
        render(canvas);
        preview_ok = preview_ok && !preview_active() && GetPixel(canvas, cell.x, cell.y) == covered;
        hazard = make_point(N * 0.75, N / 2 + 0.5);
        update_rays();
        for (i = 0; i < N - 1; i++) move_player(0, -1);
        render(canvas);
        reveal_ok = covered == RGB(17,26,49) && original != covered &&
                    GetPixel(canvas, cell.x, cell.y) == original;
        SelectObject(canvas, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (canvas) DeleteDC(canvas);
    ReleaseDC(NULL, screen);
    if (!reveal_ok) return 3;
    if (!preview_ok) return 8;
    claimed = (N - 2) * (N - 2);
    for (i = 0; i < 62; i++) tick();
    if (level != 2 || !image_dc) return 4;
    visited = 1;
    while (lstrcmpiW(image_name, first)) {
        if (++visited > image_count) return 5;
        next_image();
        if (!image_dc) return 6;
    }
    /* Log the first slot so repeated launches can verify that order varies. */
    if (WideCharToMultiByte(CP_UTF8, 0, first, -1, first_utf8, sizeof first_utf8, NULL, NULL))
        printf("%s\n", first_utf8);
    return 0;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE previous, LPSTR args, int show)
{
    static const char whitespace[] = " \t\r\n\v\f";
    size_t option_length;
    char option[32];
    WNDCLASSA cls = {0};
    BOOL images_initialized;
    RECT frame = {0, 0, WIDTH * 2, HEIGHT * 2};
    int w, h;
    int x, y;
    RECT work;
    HWND window;
    BOOL precise_timer;
    MSG msg;
    int message_result;
    (void)previous;
    args += strspn(args, whitespace);
    option_length = strcspn(args, whitespace);
    if (option_length >= sizeof option) option_length = 0;
    memcpy(option, args, option_length);
    option[option_length] = 0;
    if (!strcmp(option, "--selftest")) {
        int result = selftest();
        release_buffer(&terrain_buffer);
        return result;
    }
    if (!strcmp(option, "--audio-test")) {
        int i;
        BOOL completed;
        if (!start_audio()) return 1;
        service_audio(FALSE);
        for (i = 0; i < 30 && !(sound_headers[0].dwFlags & WHDR_DONE); i++) Sleep(10);
        completed = sound_device && (sound_headers[0].dwFlags & WHDR_DONE);
        close_audio();
        return completed ? 0 : 2;
    }
    if (!strcmp(option, "--image-test")) {
        int result;
        if (!init_images()) return 7;
        result = image_selftest();
        release_buffer(&terrain_buffer);
        close_images();
        return result;
    }
    if (!strcmp(option, "--joystick-test")) {
        JOYINFOEX state;
        if (!poll_joystick(&state)) return 1;
        printf("%s (device %u): X=%lu Y=%lu buttons=%u POV=%s\n", caps.szPname,
               joystick, (unsigned long)state.dwXpos, (unsigned long)state.dwYpos,
               caps.wNumButtons, caps.wCaps & JOYCAPS_HASPOV ? "yes" : "no");
        return 0;
    }
    SetProcessDPIAware();
    cls.lpfnWndProc = handle;
    cls.hInstance = inst;
    cls.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    cls.hCursor = LoadCursor(NULL, IDC_ARROW);
    cls.lpszClassName = "Kixx";
    if (!RegisterClassA(&cls)) return 1;
    images_initialized = init_images();
    new_game();
    AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
    w = frame.right - frame.left;
    h = frame.bottom - frame.top;
    x = CW_USEDEFAULT;
    y = CW_USEDEFAULT;
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0)) {
        int max_h = work.bottom - work.top;
        int max_w = work.right - work.left;
        if (h > max_h && max_h > 0) {
            w = w * max_h / h;
            h = max_h;
        }
        if (w > max_w && max_w > 0) {
            h = h * max_w / w;
            w = max_w;
        }
        x = work.left + (max_w - w) / 2;
        y = work.top + (max_h - h) / 2;
    }
    window = CreateWindowA(cls.lpszClassName, game_title, WS_OVERLAPPEDWINDOW,
                           x, y, w, h, NULL, NULL, inst, NULL);
    if (!window) {
        if (images_initialized) close_images();
        return 1;
    }
    start_audio();
    precise_timer = timeBeginPeriod(1) == TIMERR_NOERROR;
    SetTimer(window, 1, 10, NULL);
    ShowWindow(window, show);
    while ((message_result = GetMessageA(&msg, NULL, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    if (precise_timer) timeEndPeriod(1);
    close_audio();
    release_buffer(&window_buffer);
    release_buffer(&canvas_buffer);
    release_buffer(&terrain_buffer);
    if (images_initialized) close_images();
    return message_result < 0 ? 1 : (int)msg.wParam;
}
