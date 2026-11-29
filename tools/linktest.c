/* M1 check: all generated units compile and link against the runtime; dispatch tables are sorted. */
#include "../src/rt/rt.h"
#include <stdio.h>
#include <stdlib.h>

#define UNIT(n) extern const rt_func_t rt_tab_##n[]; extern const unsigned rt_tab_##n##_n;
UNIT(gm) UNIT(gameover) UNIT(logo)

static int check(const char *name, const rt_func_t *t, unsigned n)
{
    for (unsigned i = 1; i < n; i++)
        if (t[i - 1].addr >= t[i].addr) { printf("%s: table not sorted at %u\n", name, i); return 1; }
    printf("%-10s %4u functions  $%06X..$%06X\n", name, n, t[0].addr, t[n - 1].addr);
    return 0;
}

int main(void)
{
    MEM = calloc(1, 1 << 24);
    int bad = check("gm", rt_tab_gm, rt_tab_gm_n) + check("gameover", rt_tab_gameover, rt_tab_gameover_n) +
              check("logo", rt_tab_logo, rt_tab_logo_n);
    rt_register_unit("gm", rt_tab_gm, rt_tab_gm_n, 1);
    rt_register_unit("gameover", rt_tab_gameover, rt_tab_gameover_n, 0);
    rt_register_unit("logo", rt_tab_logo, rt_tab_logo_n, 0);
    printf(bad ? "FAIL\n" : "OK\n");
    return bad;
}
