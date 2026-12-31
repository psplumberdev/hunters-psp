#define PROBE_HOST_TEST
#define main startup_main
#include "main.c"
#undef main
#include <assert.h>

static uint32_t reference_sqrt(uint64_t value) {
    uint64_t low=0, high=0xffffffffu;
    while(low<high) {
        uint64_t mid=(low+high+1)/2;
        if(mid*mid<=value) low=mid; else high=mid-1;
    }
    return (uint32_t)low;
}

int main(void) {
    const struct { unsigned mode; uint32_t lo, hi, expected; } cases[] = {
        {0, 144, 0, 12}, {0, 65536, 0, 256},
        {0, 0xffffffffu, 0, 65535},
        {1, 0, 1, 65536}, {1, 0xffffffffu, 0xffffffffu, 0xffffffffu}
    };
    unsigned failed = 0;
    for(unsigned i=0; i<sizeof(cases)/sizeof(cases[0]); ++i) {
        math_sqrtcnt=cases[i].mode;
        math_sqrt_val[0]=cases[i].lo;
        math_sqrt_val[1]=cases[i].hi;
        math_finish_sqrt();
        unsigned bad=math_sqrt_res!=cases[i].expected;
        failed+=bad;
        printf("SQRT mode=%u input=%08X%08X actual=%u expected=%u %s\n",
               cases[i].mode,cases[i].hi,cases[i].lo,math_sqrt_res,
               cases[i].expected,bad?"FAIL":"PASS");
    }
    uint64_t state=0x13579bdf2468acefull;
    for(unsigned mode=0;mode<2;mode++) for(unsigned i=0;i<4096;i++) {
        state^=state<<13; state^=state>>7; state^=state<<17;
        math_sqrtcnt=mode;
        math_sqrt_val[0]=(uint32_t)state; math_sqrt_val[1]=(uint32_t)(state>>32);
        math_finish_sqrt();
        assert(math_sqrt_res==reference_sqrt(mode?state:(uint32_t)state));
    }
    for(unsigned mode=0;mode<4;mode++) {
        math_divcnt=mode;
        math_div_numer[0]=17; math_div_numer[1]=0;
        math_div_denom[0]=0; math_div_denom[1]=1;
        math_finish_div();
        assert(!(math_divcnt&0x4000u)); /* status checks all 64 denominator bits */
        math_div_denom[1]=0; math_finish_div();
        assert(math_divcnt&0x4000u);
    }
    puts("MATH_WIDTHS PASS: 8192 independent integer-root cases; DIV status modes 0-3");
    return failed?1:0;
}
