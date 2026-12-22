#include "display.h"

#include "stock_tables.h"

void display_number(display_state *d, int n)
{
    d->r[4] = stock_font_digits[n % 10];
    d->r[3] = stock_font_digits[(n / 10) % 10];
    d->r[2] = stock_font_digits[n / 100];
}

void display_number_logged(display_state *d, int n)
{
    d->logged_prev = d->logged;
    d->logged = (uint8_t)n;
    display_number(d, n);
}

void display_symbol(display_state *d, uint8_t g)
{
    d->r[4] = stock_font_digits[g];
    d->r[3] = stock_font_digits[g];
    d->r[2] = stock_font_digits[g];
}

void display_dashed(display_state *d, uint8_t g)
{
    d->r[4] = stock_font_digits[11];
    d->r[3] = stock_font_digits[g];
    d->r[2] = stock_font_digits[11];
}

void display_two(display_state *d, int n)
{
    d->r[4] = stock_font_digits[11];
    d->r[3] = stock_font_digits[n % 10];
    d->r[2] = stock_font_digits[n / 10];
}
