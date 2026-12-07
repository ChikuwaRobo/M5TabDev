#include "vision.h"

enum {
    MAX_GRID_WIDTH = MAX_IMAGE_WIDTH / SAMPLE_STEP + 2,
    MAX_GRID_HEIGHT = MAX_IMAGE_HEIGHT / SAMPLE_STEP + 2,
    MAX_GRID_CELLS = MAX_GRID_WIDTH * MAX_GRID_HEIGHT
};

_Static_assert(MAX_GRID_CELLS <= UINT16_MAX, "Grid indices must fit in uint16_t");

// One zero border around the grid removes bounds checks from the flood fill.
static uint8_t orange[MAX_GRID_CELLS];
static uint16_t pending[MAX_GRID_CELLS];

static inline bool is_orange(uint16_t pixel)
{
    int red = pixel >> 11;
    int green = (pixel >> 5) & 63;
    int blue = pixel & 31;
    return red >= 16 && green >= 13 && red - blue >= 9 &&
           green >= 2 * blue + 4 && 4 * green >= 3 * red &&
           4 * green <= 7 * red;
}

ball_t find_orange_ball(const uint16_t *pixels, const image_layout_t *image)
{
    unsigned cols = image->width / SAMPLE_STEP;
    unsigned rows = image->height / SAMPLE_STEP;
    unsigned stride = cols + 2;

    for (unsigned y = 0; y < rows; ++y) {
        const uint16_t *line = pixels + (y * SAMPLE_STEP + SAMPLE_STEP / 2) * image->pitch;
        uint8_t *mask = &orange[(y + 1) * stride + 1];
        for (unsigned x = 0; x < cols; ++x) {
            mask[x] = is_orange(line[x * SAMPLE_STEP + SAMPLE_STEP / 2]);
        }
    }

    ball_t best = {0};
    for (unsigned cell = stride + 1; cell < (rows + 1) * stride; ++cell) {
        if (!orange[cell]) {
            continue;
        }

        unsigned left = cols + 1, top = rows + 1, right = 0, bottom = 0;
        unsigned sum_x = 0, sum_y = 0;
        unsigned count = 1;
        orange[cell] = 0;
        pending[0] = (uint16_t)cell;
        for (unsigned next = 0; next < count; ++next) {
            unsigned index = pending[next];
            unsigned y = index / stride;
            unsigned x = index - y * stride;
            if (x < left) left = x;
            if (x > right) right = x;
            if (y < top) top = y;
            if (y > bottom) bottom = y;
            sum_x += x;
            sum_y += y;

            const unsigned neighbors[] = {index - 1, index + 1, index - stride, index + stride};
            for (unsigned n = 0; n < 4; ++n) {
                unsigned neighbor = neighbors[n];
                if (orange[neighbor]) {
                    orange[neighbor] = 0;
                    pending[count++] = (uint16_t)neighbor;
                }
            }
        }

        unsigned width = right - left + 1;
        unsigned height = bottom - top + 1;
        unsigned box = width * height;
        if (count < 7 || count <= best.area || width < 3 || height < 3 ||
            5 * width > 8 * height || 5 * height > 8 * width ||
            100 * count < 45 * box ||
            (width >= 6 && height >= 6 && 100 * count > 94 * box)) {
            continue;
        }

        best = (ball_t) {
            .x = ((sum_x - count) * SAMPLE_STEP + count / 2) / count + SAMPLE_STEP / 2,
            .y = ((sum_y - count) * SAMPLE_STEP + count / 2) / count + SAMPLE_STEP / 2,
            .width = width * SAMPLE_STEP,
            .height = height * SAMPLE_STEP,
            .area = count,
        };
    }
    return best;
}

unsigned center_luma_q8(const uint16_t *pixels, const image_layout_t *image)
{
    unsigned sum = 0, count = 0;
    for (unsigned y = 3 * image->height / 8; y < 5 * image->height / 8; y += SAMPLE_STEP) {
        const uint16_t *line = pixels + y * image->pitch;
        for (unsigned x = 3 * image->width / 8; x < 5 * image->width / 8; x += SAMPLE_STEP) {
            uint16_t p = line[x];
            sum += 10 * (p >> 11) + 9 * ((p >> 5) & 63) + 4 * (p & 31);
            ++count;
        }
    }
    // 1001 is the weighted sum for white. Keep fractional luma for weak reflections.
    return ((uint64_t)sum * 255 * LUMA_SCALE + 500 * count) / (1001 * count);
}
