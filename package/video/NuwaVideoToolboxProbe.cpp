/* SPDX-License-Identifier: GPL-2.0-only */
/* Adapted from pubglite55-UniXNU-nuwa/package/VideoToolboxProbe.cpp (GPL-2.0-only).
 * Registers AppleVideoToolboxParavirtualizationDriver once NuwaVideoProbe has the iris
 * platform up; vt-paravirt=0 leaves VideoToolbox its own software codecs. */
extern "C" int vt_paravirt_attach(void);
extern "C" volatile int native_vtpv_stats[4];
volatile int native_vtpv_stats[4];

extern "C" void qcom_iris_video_publish(void)
{
    native_vtpv_stats[0] = vt_paravirt_attach() ? -1 : 1;
}
