/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for #16 IMX989 sensor table & AEC exposure/gain convergence. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "NuwaCamProbeCore.h"
#include "NuwaCamAecCore.h"

int main(void) {
    assert(nuwa_cam_validate_sensor_table() == 0);
    const NuwaCamSensorSpec *w = &kNuwaCamSensors[0];
    assert(strcmp(w->name, "wide") == 0);
    assert(strcmp(w->sensor_model, "IMX989") == 0);
    assert(w->csiphy_index == 2u);
    assert(w->sda_gpio == 112u && w->scl_gpio == 113u);
    assert(w->mclk_gpio == 102u && w->reset_gpio == 118u);
    assert(w->i2c_slave_7bit == 0x10u && w->id_reg == 0x0016u && w->id_bytes == 2u);
    assert(nuwa_cam_rail_is_shared("bobb2") == 1);
    assert(nuwa_cam_rail_is_shared("ldom5") == 1);
    assert(nuwa_cam_rail_is_shared("ldob14") == 1);

    /* AEC convergence from dark frame (avg=8) toward target (96). */
    NuwaCamAecState a;
    nuwa_cam_aec_init_s5kjn1(&a);
    const uint32_t init_exp = a.exposure_lines;
    assert(nuwa_cam_aec_step(&a, 8u, 96u) == 1);
    assert(a.exposure_lines > init_exp);
    for (int i = 0; i < 8; ++i) (void)nuwa_cam_aec_step(&a, 8u, 96u);
    assert(a.exposure_lines == a.max_exp);
    assert(a.gain_reg >= 64u && a.gain_reg <= a.max_gain);

    puts("TEST_NUWA_CAM_IMX989 PASS");
    return 0;
}
