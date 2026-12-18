#include <assert.h>
#include <stdio.h>
#include "../package/nuwa-touch/NuwaEdgeFilter.h"

int main(void) {
    struct nuwa_edge_filter_state st = {false, 0};

    /* 1. Tap at rx=100 (10px from bezel, previously dropped by 160px deadzone) passes immediately */
    struct nuwa_edge_point p1 = {100, 5000, 0};
    assert(nuwa_edge_filter_select(&st, false, &p1, 1) == 0);
    assert(!st.palm_suppressed);

    /* 2. Static curved-bezel grip at rx=40 (< 80) is suppressed */
    struct nuwa_edge_point p2 = {40, 8000, 0};
    assert(nuwa_edge_filter_select(&st, false, &p2, 1) == -1);
    assert(st.palm_suppressed);

    /* 3. Edge-back swipe moving inward past 80px strip releases immediately */
    struct nuwa_edge_point p3 = {170, 8000, 0};
    assert(nuwa_edge_filter_select(&st, false, &p3, 1) == 0);
    assert(!st.palm_suppressed);

    /* 4. Bottom keyboard zone (ry >= 21000) is always exempt */
    struct nuwa_edge_point p4 = {25, 25000, 0};
    assert(nuwa_edge_filter_select(&st, false, &p4, 1) == 0);

    /* 5. Bezel palm on pts[0] + active finger on pts[1] promotes pts[1] on Frame 1 AND Frame 2 (hid_down=true) */
    struct nuwa_edge_point p5[2] = {{30, 9000, 0}, {7200, 12000, 1}};
    assert(nuwa_edge_filter_select(&st, false, p5, 2) == 1);
    assert(nuwa_edge_filter_select(&st, true, p5, 2) == 1);

    /* 6. Lift resets palm_suppressed */
    st.palm_suppressed = true;
    assert(nuwa_edge_filter_select(&st, false, NULL, 0) == -1);
    assert(!st.palm_suppressed);

    printf("test_nuwa_touch_edge: 7/7 PASS\n");
    return 0;
}
