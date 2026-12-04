# nuwa captured FDT resource references

Input SHA-256: `febcc784a5d9abca32cf383970c5f72b35f80c45d9d933f8a037329864757571`; bytes: 938828.

Reproduce: `node scripts/nuwa-fdt-resources.js out/20261126-recovery-readonly/recovery/fdt.bin > docs/nuwa-fdt-resources-20261126.md`

Captured recovery FDT, not evidence of runtime enablement or current iOS state. Node selection is name/compatible matching; provider traversal follows only explicitly recognized binding properties. Values are raw cells, not semantic clock/reset IDs. Absent properties are not inferred. IRQ specifiers are raw, including interrupt-parent inheritance; interrupt-map translation is not performed.

| Node / selection | Property | Provider path and raw argument cells / issue |
|---|---|---|
| `/reserved-memory/cpusys_vm_region@80a00000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x80a00000 0x0 0x400000 |
| `/reserved-memory/adsp_mhi_region@81f00000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x81f00000 0x0 0x20000 |
| `/reserved-memory/q6_mpss_dtb_region@9b000000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x9b000000 0x0 0x80000 |
| `/reserved-memory/gpu_micro_code_region@9b09a000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x9b09a000 0x0 0x2000 |
| `/reserved-memory/cdsp_region@9c900000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x9c900000 0x0 0x2000000 |
| `/reserved-memory/q6_cdsp_dtb_region@9e900000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x9e900000 0x0 0x80000 |
| `/reserved-memory/q6_adsp_dtb_region@9e980000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x9e980000 0x0 0x80000 |
| `/reserved-memory/adspslpi_region@9ea00000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x9ea00000 0x0 0x4680000 |
| `/reserved-memory/dump_display_region@a4a80000` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0xa4a80000 0x0 0x800 |
| `/reserved-memory/cdsp_eva_region` (selected) | node | compatible=shared-dma-pool; status=(absent) |
| `/reserved-memory/adsp_heap_region` (selected) | node | compatible=shared-dma-pool; status=(absent) |
| `/reserved-memory/secure_cdsp_region` (selected) | node | compatible=shared-dma-pool; status=(absent) |
| `/reserved-memory/non_secure_display_region` (selected) | node | compatible=shared-dma-pool; status=(absent) |
| `/reserved-memory/audio_cma_region` (selected) | node | compatible=shared-dma-pool; status=(absent) |
| `/reserved-memory/sdsp_region` (selected) | node | compatible=shared-dma-pool; status=(absent) |
| `/cpus` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu@0` (selected) | node | compatible=qcom,kryo; status=(absent); reg raw=0x0 0x0 |
| `/cpus/cpu@0` | `power-domains` | `/soc/psci/cpu-pd0` args=[] |
| `/cpus/cpu@0/l2-cache` (selected) | node | compatible=arm,arch-cache; status=(absent) |
| `/cpus/cpu@0/l2-cache/l3-cache` (selected) | node | compatible=arm,arch-cache; status=(absent) |
| `/cpus/cpu@100` (selected) | node | compatible=qcom,kryo; status=(absent); reg raw=0x0 0x100 |
| `/cpus/cpu@100` | `power-domains` | `/soc/psci/cpu-pd1` args=[] |
| `/cpus/cpu@100/l2-cache` (selected) | node | compatible=arm,arch-cache; status=(absent) |
| `/cpus/cpu@200` (selected) | node | compatible=qcom,kryo; status=(absent); reg raw=0x0 0x200 |
| `/cpus/cpu@200` | `power-domains` | `/soc/psci/cpu-pd2` args=[] |
| `/cpus/cpu@300` (selected) | node | compatible=qcom,kryo; status=(absent); reg raw=0x0 0x300 |
| `/cpus/cpu@300` | `power-domains` | `/soc/psci/cpu-pd3` args=[] |
| `/cpus/cpu@300/l2-cache` (selected) | node | compatible=arm,arch-cache; status=(absent) |
| `/cpus/cpu@400` (selected) | node | compatible=qcom,kryo; status=(absent); reg raw=0x0 0x400 |
| `/cpus/cpu@400` | `power-domains` | `/soc/psci/cpu-pd4` args=[] |
| `/cpus/cpu@400/l2-cache` (selected) | node | compatible=arm,arch-cache; status=(absent) |
| `/cpus/cpu@500` (selected) | node | compatible=qcom,kryo; status=(absent); reg raw=0x0 0x500 |
| `/cpus/cpu@500` | `power-domains` | `/soc/psci/cpu-pd5` args=[] |
| `/cpus/cpu@500/l2-cache` (selected) | node | compatible=arm,arch-cache; status=(absent) |
| `/cpus/cpu@600` (selected) | node | compatible=qcom,kryo; status=(absent); reg raw=0x0 0x600 |
| `/cpus/cpu@600` | `power-domains` | `/soc/psci/cpu-pd6` args=[] |
| `/cpus/cpu@600/l2-cache` (selected) | node | compatible=arm,arch-cache; status=(absent) |
| `/cpus/cpu@700` (selected) | node | compatible=qcom,kryo; status=(absent); reg raw=0x0 0x700 |
| `/cpus/cpu@700` | `power-domains` | `/soc/psci/cpu-pd7` args=[] |
| `/cpus/cpu@700/l2-cache` (selected) | node | compatible=arm,arch-cache; status=(absent) |
| `/cpus/cpu-map` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster0` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster0/core0` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster0/core1` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster0/core2` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster1` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster1/core0` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster1/core1` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster1/core2` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster1/core3` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster2` (selected) | node | compatible=(none); status=(absent) |
| `/cpus/cpu-map/cluster2/core0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/dsi_pll_codes` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 0x0 |
| `/soc/interconnect@7e40000` (selected) | node | compatible=qcom,kalama-lpass_ag_noc; status=(absent); reg raw=0x7e40000 0xe080 |
| `/soc/interconnect@7400000` (selected) | node | compatible=qcom,kalama-lpass_lpiaon_noc; status=(absent); reg raw=0x7400000 0x19080 |
| `/soc/interconnect@7430000` (selected) | node | compatible=qcom,kalama-lpass_lpicx_noc; status=(absent); reg raw=0x7430000 0x3a200 |
| `/soc/pinctrl@f000000/wcd938x_reset_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/wcd938x_reset_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/wcd938x_reset_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/wcd938x_reset_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/wcd938x_reset_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/wcd938x_reset_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/usb_phy_ps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/usb_phy_ps/usb3phy_portselect_default` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/usb_phy_ps/usb3phy_portselect_default/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/usb_phy_ps/usb3phy_portselect_default/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/usb_phy_ps/usb3phy_portselect_gpio` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/usb_phy_ps/usb3phy_portselect_gpio/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/usb_phy_ps/usb3phy_portselect_gpio/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi_suspend` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi_suspend/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi_suspend/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi1_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi1_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi1_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi1_suspend` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi1_suspend/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/pmx_sde/sde_dsi1_suspend/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/sbu_uart_en_ctrl/uart_audio_en_idle` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/sbu_uart_en_ctrl/uart_audio_en_idle/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/sbu_uart_en_ctrl/uart_audio_en_idle/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/sbu_uart_en_ctrl/uart_audio_en_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/sbu_uart_en_ctrl/uart_audio_en_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000/sbu_uart_en_ctrl/uart_audio_en_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/cpuss-sleep-stats@17800054` (selected) | node | compatible=qcom,cpuss-sleep-stats; status=(absent); reg raw=0x17800054 0x4 0x17810054 0x4 0x17820054 0x4 0x17830054 0x4 0x17840054 0x4 0x17850054 0x4 0x17860054 0x4 0x17870054 0x4 0x178a0098 0x4 0x178c0000 0x10000 |
| `/soc/ufs_phy_rx_symbol_0_clk` (selected) | node | compatible=fixed-clock; status=(absent) |
| `/soc/ufs_phy_rx_symbol_1_clk` (selected) | node | compatible=fixed-clock; status=(absent) |
| `/soc/ufs_phy_tx_symbol_0_clk` (selected) | node | compatible=fixed-clock; status=(absent) |
| `/soc/usb3_phy_wrapper_gcc_usb30_pipe_clk` (selected) | node | compatible=fixed-clock; status=(absent) |
| `/soc/clock-controller@3d90000` (selected) | node | compatible=qcom,kalama-gpucc, syscon; status=(absent); reg raw=0x3d90000 0xa000 |
| `/soc/clock-controller@3d90000` | `vdd_cx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-cxlvl/regulator-pm-v6e-s6-level` args=[] |
| `/soc/clock-controller@3d90000` | `vdd_mx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxlvl/regulator-pm-v6e-s3-level` args=[] |
| `/soc/clock-controller@3d90000` | `vdd_mxc-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxclvl/regulator-pm-v8-s5-level` args=[] |
| `/soc/clock-controller@3d90000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x0] |
| `/soc/clock-controller@3d90000` | `clocks` | `/soc/clock-controller@100000` args=[0x1e] |
| `/soc/clock-controller@3d90000` | `clocks` | `/soc/clock-controller@100000` args=[0x1f] |
| `/soc/ufsphy_mem@1d80000` (selected) | node | compatible=qcom,ufs-phy-qmp-v4-kalama; status=ok; reg raw=0x1d80000 0x1934 |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x1b] |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/clock-controller@100000` args=[0x90] |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/clock-controller@1fc0000` args=[0x2] |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/clock-controller@100000` args=[0x94] |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/clock-controller@100000` args=[0x96] |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/clock-controller@100000` args=[0x98] |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/clock-controller@100000` args=[0x93] |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/clock-controller@100000` args=[0x95] |
| `/soc/ufsphy_mem@1d80000` | `clocks` | `/soc/clock-controller@100000` args=[0x97] |
| `/soc/ufsphy_mem@1d80000` | `resets` | `/soc/ufshc@1d84000` args=[0x0] |
| `/soc/ufsphy_mem@1d80000` | `vdda-phy-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldod1/regulator-pm-v6d-l1` args=[] |
| `/soc/ufsphy_mem@1d80000` | `vdda-pll-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe3/regulator-pm-v6e-l3` args=[] |
| `/soc/ufsphy_mem@1d80000` | `vdd-phy-gdsc-supply` | `/soc/qcom,gdsc@19e000` args=[] |
| `/soc/ufsphy_mem@1d80000` | `vdda-qref-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe1/regulator-pm-v6e-l1` args=[] |
| `/soc/ufshc@1d84000` (selected) | node | compatible=qcom,ufshc; status=ok; reg raw=0x1d84000 0x3000 0x1d88000 0x8000 0x1d90000 0x9000 |
| `/soc/ufshc@1d84000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x109, 0x4] |
| `/soc/ufshc@1d84000` | `phys` | `/soc/ufsphy_mem@1d80000` args=[] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/clock-controller@100000` args=[0x8a] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/clock-controller@100000` args=[0x1] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/clock-controller@100000` args=[0x89] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/clock-controller@100000` args=[0x99] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/clock-controller@100000` args=[0x8d] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x4] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/clock-controller@100000` args=[0x97] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/clock-controller@100000` args=[0x93] |
| `/soc/ufshc@1d84000` | `clocks` | `/soc/clock-controller@100000` args=[0x95] |
| `/soc/ufshc@1d84000` | `interconnects` | `/soc/interconnect@16e0000` args=[0x33] |
| `/soc/ufshc@1d84000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/ufshc@1d84000` | `interconnects` | `/soc/interconnect@24100000` args=[0x2] |
| `/soc/ufshc@1d84000` | `interconnects` | `/soc/interconnect@1600000` args=[0x225] |
| `/soc/ufshc@1d84000` | `iommus` | `/soc/apps-smmu@15000000` args=[0x60, 0x0] |
| `/soc/ufshc@1d84000` | `vdd-hba-supply` | `/soc/qcom,gdsc@177004` args=[] |
| `/soc/ufshc@1d84000` | `vcc-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob17/regulator-pm-humu-l17` args=[] |
| `/soc/ufshc@1d84000` | `vccq-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldog1/regulator-pm-v6g-l1` args=[] |
| `/soc/ufshc@1d84000` | `qcom,vddp-ref-clk-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldog3/regulator-pm-v6g-l3` args=[] |
| `/soc/ufshc@1d84000` | `qcom,vccq-parent-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-smpg4/regulator-pm-v6g-s4` args=[] |
| `/soc/ufshc@1d84000` | `reset-gpios` | `/soc/pinctrl@f000000` args=[0xd2, 0x1] |
| `/soc/ufshc@1d84000` | `resets` | `/soc/clock-controller@100000` args=[0x18] |
| `/soc/ufshc@1d84000/qos0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/ufshc@1d84000/qos1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-adsp` (selected) | node | compatible=qcom,smp2p; status=(absent) |
| `/soc/qcom,smp2p-adsp` | `interrupts` | `/soc/qcom,ipcc@408000` args=[0x3, 0x2, 0x1] |
| `/soc/qcom,smp2p-adsp/master-kernel` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-adsp/slave-kernel` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-adsp/sleepstate-out` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-adsp/qcom,sleepstate-in` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-adsp/qcom,smp2p-rdbg2-out` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-adsp/qcom,smp2p-rdbg2-in` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-cdsp` (selected) | node | compatible=qcom,smp2p; status=(absent) |
| `/soc/qcom,smp2p-cdsp` | `interrupts` | `/soc/qcom,ipcc@408000` args=[0x6, 0x2, 0x1] |
| `/soc/qcom,smp2p-cdsp/master-kernel` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-cdsp/slave-kernel` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-cdsp/qcom,smp2p-rdbg5-out` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,smp2p-cdsp/qcom,smp2p-rdbg5-in` (selected) | node | compatible=(none); status=(absent) |
| `/soc/adsp-sleepmon` (selected) | node | compatible=qcom,adsp-sleepmon; status=(absent) |
| `/soc/qcom,msm-cdsp-loader` (selected) | node | compatible=qcom,cdsp-loader; status=(absent) |
| `/soc/qcom,msm-adsprpc-mem` (selected) | node | compatible=qcom,msm-adsprpc-mem-region; status=(absent) |
| `/soc/remoteproc-adsp@03000000` (selected) | node | compatible=qcom,kalama-adsp-pas; status=ok; reg raw=0x3000000 0x10000 |
| `/soc/remoteproc-adsp@03000000` | `cx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-lcxlvl/regulator-pm-v6d-s4-level` args=[] |
| `/soc/remoteproc-adsp@03000000` | `mx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-lmxlvl/regulator-pm-v6d-l2-level` args=[] |
| `/soc/remoteproc-adsp@03000000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x0] |
| `/soc/remoteproc-adsp@03000000` | `interconnects` | `/soc/interconnect@7430000` args=[0x29] |
| `/soc/remoteproc-adsp@03000000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/remoteproc-adsp@03000000` | `interconnects` | `/soc/interconnect@1700000` args=[0x27] |
| `/soc/remoteproc-adsp@03000000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/remoteproc-adsp@03000000` | `interrupts-extended` | `/soc/interrupt-controller@b220000` args=[0x6, 0x1] |
| `/soc/remoteproc-adsp@03000000` | `interrupts-extended` | `/soc/qcom,smp2p-adsp/slave-kernel` args=[0x0, 0x0] |
| `/soc/remoteproc-adsp@03000000` | `interrupts-extended` | `/soc/qcom,smp2p-adsp/slave-kernel` args=[0x2, 0x0] |
| `/soc/remoteproc-adsp@03000000` | `interrupts-extended` | `/soc/qcom,smp2p-adsp/slave-kernel` args=[0x1, 0x0] |
| `/soc/remoteproc-adsp@03000000` | `interrupts-extended` | `/soc/qcom,smp2p-adsp/slave-kernel` args=[0x3, 0x0] |
| `/soc/remoteproc-adsp@03000000` | `interrupts-extended` | `/soc/qcom,smp2p-adsp/slave-kernel` args=[0x7, 0x0] |
| `/soc/remoteproc-adsp@03000000/glink-edge` (selected) | node | compatible=(none); status=(absent) |
| `/soc/remoteproc-adsp@03000000/glink-edge` | `interrupts` | `/soc/qcom,ipcc@408000` args=[0x3, 0x0, 0x1] |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,adsp_qrtr` (selected) | node | compatible=(none); status=(absent) |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,msm_fastrpc_rpmsg` (selected) | node | compatible=qcom,msm-fastrpc-rpmsg; status=(absent) |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,msm_adspsleepmon_rpmsg` (selected) | node | compatible=qcom,msm-adspsleepmon-rpmsg; status=(absent) |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,pmic_glink_rpmsg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,pmic_glink_log_rpmsg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,gpr` (selected) | node | compatible=qcom,gpr; status=(absent); reg raw=0x2 |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,gpr/spf_core` (selected) | node | compatible=qcom,spf_core; status=(absent); reg raw=0x3 |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,gpr/audio-pkt` (selected) | node | compatible=qcom,audio-pkt; status=(absent); reg raw=0x17 |
| `/soc/remoteproc-adsp@03000000/glink-edge/qcom,gpr/q6prm` (selected) | node | compatible=qcom,audio_prm; status=(absent); reg raw=0x7 |
| `/soc/remoteproc-cdsp@32300000` (selected) | node | compatible=qcom,kalama-cdsp-pas; status=ok; reg raw=0x32300000 0x10000 |
| `/soc/remoteproc-cdsp@32300000` | `cx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-cxlvl/regulator-pm-v6e-s6-level` args=[] |
| `/soc/remoteproc-cdsp@32300000` | `mx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxclvl/regulator-pm-v8-s5-level` args=[] |
| `/soc/remoteproc-cdsp@32300000` | `nsp-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-nsplvl/regulator-pm-v8-s1-level` args=[] |
| `/soc/remoteproc-cdsp@32300000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x0] |
| `/soc/remoteproc-cdsp@32300000` | `interconnects` | `/soc/interconnect@320c0000` args=[0x2a] |
| `/soc/remoteproc-cdsp@32300000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/remoteproc-cdsp@32300000` | `interconnects` | `/soc/interconnect@1700000` args=[0x27] |
| `/soc/remoteproc-cdsp@32300000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/remoteproc-cdsp@32300000` | `interrupts-extended` | `/soc/interrupt-controller@17100000` args=[0x0, 0x242, 0x1] |
| `/soc/remoteproc-cdsp@32300000` | `interrupts-extended` | `/soc/qcom,smp2p-cdsp/slave-kernel` args=[0x0, 0x0] |
| `/soc/remoteproc-cdsp@32300000` | `interrupts-extended` | `/soc/qcom,smp2p-cdsp/slave-kernel` args=[0x2, 0x0] |
| `/soc/remoteproc-cdsp@32300000` | `interrupts-extended` | `/soc/qcom,smp2p-cdsp/slave-kernel` args=[0x1, 0x0] |
| `/soc/remoteproc-cdsp@32300000` | `interrupts-extended` | `/soc/qcom,smp2p-cdsp/slave-kernel` args=[0x3, 0x0] |
| `/soc/remoteproc-cdsp@32300000` | `interrupts-extended` | `/soc/qcom,smp2p-cdsp/slave-kernel` args=[0x7, 0x0] |
| `/soc/remoteproc-cdsp@32300000/glink-edge` (selected) | node | compatible=(none); status=(absent) |
| `/soc/remoteproc-cdsp@32300000/glink-edge` | `interrupts` | `/soc/qcom,ipcc@408000` args=[0x6, 0x0, 0x1] |
| `/soc/remoteproc-cdsp@32300000/glink-edge/qcom,cdsp_qrtr` (selected) | node | compatible=(none); status=(absent) |
| `/soc/remoteproc-cdsp@32300000/glink-edge/qcom,msm_fastrpc_rpmsg` (selected) | node | compatible=qcom,msm-fastrpc-rpmsg; status=(absent) |
| `/soc/remoteproc-cdsp@32300000/glink-edge/qcom,msm_cdsprm_rpmsg` (selected) | node | compatible=qcom,msm-cdsprm-rpmsg; status=(absent) |
| `/soc/remoteproc-cdsp@32300000/glink-edge/qcom,msm_cdsprm_rpmsg/qcom,msm_cdsp_rm` (selected) | node | compatible=qcom,msm-cdsp-rm; status=(absent) |
| `/soc/thermal-zones/cpuss-0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-0/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-0/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-0/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-1/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-1/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-1/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-2/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-2/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-2/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-3/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-3/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/cpuss-3/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-0/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-0/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-0/trips/thermal-hal-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-0/trips/tj_cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-0/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-0/cooling-maps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-0/cooling-maps/gpu0_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-1/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-1/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-1/trips/thermal-hal-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-1/trips/tj_cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-1/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-1/cooling-maps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-1/cooling-maps/gpu1_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-2/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-2/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-2/trips/thermal-hal-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-2/trips/tj_cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-2/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-2/cooling-maps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-2/cooling-maps/gpu2_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-3/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-3/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-3/trips/thermal-hal-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-3/trips/tj_cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-3/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-3/cooling-maps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-3/cooling-maps/gpu3_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-4` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-4/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-4/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-4/trips/thermal-hal-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-4/trips/tj_cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-4/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-4/cooling-maps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-4/cooling-maps/gpu4_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-5` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-5/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-5/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-5/trips/thermal-hal-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-5/trips/tj_cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-5/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-5/cooling-maps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-5/cooling-maps/gpu5_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-6` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-6/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-6/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-6/trips/thermal-hal-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-6/trips/tj_cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-6/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-6/cooling-maps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-6/cooling-maps/gpu6_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-7` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-7/trips` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-7/trips/thermal-engine-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-7/trips/thermal-hal-config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-7/trips/tj_cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-7/trips/reset-mon-cfg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-7/cooling-maps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/gpuss-7/cooling-maps/gpu7_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550-bcl-lvl0/cooling-maps/vph_cdsp0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550-bcl-lvl0/cooling-maps/vph_gpu0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550-bcl-lvl1/cooling-maps/vph_cdsp1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550-bcl-lvl1/cooling-maps/vph_gpu1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550-bcl-lvl2/cooling-maps/vph_cdsp2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550-bcl-lvl2/cooling-maps/vph_gpu2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550b-bcl-lvl0/cooling-maps/lbat_cdsp0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550b-bcl-lvl0/cooling-maps/lbat_gpu0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550b-bcl-lvl1/cooling-maps/lbat_cdsp1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550b-bcl-lvl1/cooling-maps/lbat_gpu1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550b-bcl-lvl2/cooling-maps/lbat_cdsp2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550b-bcl-lvl2/cooling-maps/lbat_gpu2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/socd/cooling-maps/socd_cdsp1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/socd/cooling-maps/socd_gpu0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/pm8550vs_d_tz/cooling-maps/pm8550vs_d_gpu` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/trips/display-test-config1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/trips/display-test-config2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/trips/display-test-config3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/trips/display-test-config4` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/cooling-maps/cdsp_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/cooling-maps/gpu_cdev` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/cooling-maps/display_cdev1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/cooling-maps/display_cdev2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/cooling-maps/display_cdev3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/thermal-zones/xo-therm/cooling-maps/display_cdev4` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,spmi@c42d000/qcom,pm8550b@7/qcom,hv-haptics@f000/qcom,hap-swr-slave-reg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,spmi@c42d000/qcom,pm8550b@7/qcom,eusb2-repeater@fd00` (selected) | node | compatible=qcom,pmic-eusb2-repeater; status=(absent); reg raw=0xfd00 |
| `/soc/qcom,spmi@c42d000/qcom,pm8550b@7/qcom,eusb2-repeater@fd00` | `vdd18-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` args=[] |
| `/soc/qcom,spmi@c42d000/qcom,pm8550b@7/qcom,eusb2-repeater@fd00` | `vdd3-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob5/regulator-pm-humu-l5` args=[] |
| `/soc/qcom,spmi@c42d000/qcom,pm8550vs@3/pinctrl@8800/eusb2_repeater_reset` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,spmi@c42d000/qcom,pm8550vs@3/pinctrl@8800/eusb2_repeater_reset/eusb2_repeater_reset_default` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,spmi@c42d000/qcom,pmk8550@0/vadc@9000/pm8550b_usb_therm` (selected) | node | compatible=(none); status=(absent); reg raw=0x747 |
| `/soc/qcom,kgsl-3d0@3d00000` (selected) | node | compatible=qcom,adreno-gpu-gen7-2-1, qcom,kgsl-3d0; status=ok; reg raw=0x3d00000 0x40000 0x3d61000 0x800 0x3d50000 0x10000 0x3d8b000 0x2000 0x3d9e000 0x1000 0x10900000 0x80000 0x10048000 0x8000 0x10b05000 0x1000 |
| `/soc/qcom,kgsl-3d0@3d00000` | `interconnects` | `/soc/interconnect@24100000` args=[0x10] |
| `/soc/qcom,kgsl-3d0@3d00000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/qcom,kgsl-3d0@3d00000` | `clocks` | `/soc/clock-controller@100000` args=[0x20] |
| `/soc/qcom,kgsl-3d0@3d00000` | `clocks` | `/soc/clock-controller@100000` args=[0x21] |
| `/soc/qcom,kgsl-3d0@3d00000` | `clocks` | `/soc/clock-controller@3d90000` args=[0x0] |
| `/soc/qcom,kgsl-3d0@3d00000` | `clocks` | `/soc/power-controller@c300000` args=[] |
| `/soc/qcom,kgsl-3d0@3d00000` | `clocks` | UNDECODED: unresolved phandle 0x0 at cell 7; remaining  |
| `/soc/qcom,kgsl-3d0@3d00000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x12c, 0x4] |
| `/soc/qcom,kgsl-3d0@3d00000/zap-shader` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-mempools` (selected) | node | compatible=qcom,gpu-mempools; status=(absent) |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-mempools/qcom,gpu-mempool@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-mempools/qcom,gpu-mempool@1` (selected) | node | compatible=(none); status=(absent); reg raw=0x1 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-mempools/qcom,gpu-mempool@2` (selected) | node | compatible=(none); status=(absent); reg raw=0x2 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-mempools/qcom,gpu-mempool@3` (selected) | node | compatible=(none); status=(absent); reg raw=0x3 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-mempools/qcom,gpu-mempool@4` (selected) | node | compatible=(none); status=(absent); reg raw=0x4 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-mempools/qcom,gpu-mempool@5` (selected) | node | compatible=(none); status=(absent); reg raw=0x5 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins` (selected) | node | compatible=qcom,gpu-pwrlevel-bins; status=(absent) |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@1` (selected) | node | compatible=(none); status=(absent); reg raw=0x1 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@2` (selected) | node | compatible=(none); status=(absent); reg raw=0x2 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@3` (selected) | node | compatible=(none); status=(absent); reg raw=0x3 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@4` (selected) | node | compatible=(none); status=(absent); reg raw=0x4 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@5` (selected) | node | compatible=(none); status=(absent); reg raw=0x5 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@6` (selected) | node | compatible=(none); status=(absent); reg raw=0x6 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@7` (selected) | node | compatible=(none); status=(absent); reg raw=0x7 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0/qcom,gpu-pwrlevel@8` (selected) | node | compatible=(none); status=(absent); reg raw=0x8 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1/qcom,gpu-pwrlevel@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1/qcom,gpu-pwrlevel@1` (selected) | node | compatible=(none); status=(absent); reg raw=0x1 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1/qcom,gpu-pwrlevel@2` (selected) | node | compatible=(none); status=(absent); reg raw=0x2 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1/qcom,gpu-pwrlevel@3` (selected) | node | compatible=(none); status=(absent); reg raw=0x3 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1/qcom,gpu-pwrlevel@4` (selected) | node | compatible=(none); status=(absent); reg raw=0x4 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1/qcom,gpu-pwrlevel@5` (selected) | node | compatible=(none); status=(absent); reg raw=0x5 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1/qcom,gpu-pwrlevel@6` (selected) | node | compatible=(none); status=(absent); reg raw=0x6 |
| `/soc/qcom,kgsl-3d0@3d00000/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-1/qcom,gpu-pwrlevel@7` (selected) | node | compatible=(none); status=(absent); reg raw=0x7 |
| `/soc/ipcc-self-ping-cdsp` (selected) | node | compatible=qcom,ipcc-self-ping; status=(absent) |
| `/soc/ipcc-self-ping-cdsp` | `interrupts-extended` | `/soc/qcom,ipcc@408000` args=[0x6, 0x3, 0x4] |
| `/soc/ipcc-self-ping-adsp` (selected) | node | compatible=qcom,ipcc-self-ping; status=(absent) |
| `/soc/ipcc-self-ping-adsp` | `interrupts-extended` | `/soc/qcom,ipcc@408000` args=[0x3, 0x3, 0x4] |
| `/soc/kgsl-smmu@3da0000` (selected) | node | compatible=qcom,qsmmu-v500, qcom,adreno-smmu; status=(absent); reg raw=0x3da0000 0x40000 0x3de6000 0x40 |
| `/soc/kgsl-smmu@3da0000` | `vdd-supply` | `/soc/qcom,gdsc@3d99108` args=[] |
| `/soc/kgsl-smmu@3da0000` | `clocks` | `/soc/clock-controller@3d90000` args=[0xf] |
| `/soc/kgsl-smmu@3da0000` | `clocks` | `/soc/clock-controller@100000` args=[0x20] |
| `/soc/kgsl-smmu@3da0000` | `clocks` | `/soc/clock-controller@100000` args=[0x21] |
| `/soc/kgsl-smmu@3da0000` | `clocks` | `/soc/clock-controller@3d90000` args=[0x0] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2a1, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2a5, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2a6, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2a7, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2a8, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2a9, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2aa, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2ab, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2ac, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2ad, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2ae, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2af, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1a6, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1dc, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x23e, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x23f, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x240, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x241, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x293, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x295, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x298, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x299, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x29a, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x29c, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x29d, 0x4] |
| `/soc/kgsl-smmu@3da0000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2bb, 0x4] |
| `/soc/kgsl-smmu@3da0000/gpu_qtb@3de8000` (selected) | node | compatible=qcom,qsmmuv500-tbu, qcom,qtb500; status=(absent); reg raw=0x3de8000 0x1000 0x3dec000 0x1000 |
| `/soc/kgsl-smmu@3da0000/gpu_qtb@3de8000` | `interconnects` | `/soc/interconnect@24100000` args=[0x0] |
| `/soc/kgsl-smmu@3da0000/gpu_qtb@3de8000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/apps-smmu@15000000/lpass_qtb@503000` (selected) | node | compatible=qcom,qsmmuv500-tbu, qcom,qtb500; status=(absent); reg raw=0x503000 0x1000 0x511000 0x1000 |
| `/soc/apps-smmu@15000000/lpass_qtb@503000` | `interconnects` | `/soc/interconnect@7430000` args=[0x29] |
| `/soc/apps-smmu@15000000/lpass_qtb@503000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/iommu_test_device/usecase5_kgsl` (selected) | node | compatible=qcom,iommu-debug-usecase; status=(absent) |
| `/soc/iommu_test_device/usecase5_kgsl` | `iommus` | `/soc/kgsl-smmu@3da0000` args=[0x7, 0x0] |
| `/soc/iommu_test_device/usecase6_kgsl_dma` (selected) | node | compatible=qcom,iommu-debug-usecase; status=(absent) |
| `/soc/iommu_test_device/usecase6_kgsl_dma` | `iommus` | `/soc/kgsl-smmu@3da0000` args=[0x7, 0x0] |
| `/soc/audio_etm0` (selected) | node | compatible=qcom,coresight-remote-etm; status=(absent) |
| `/soc/audio_etm0/out-ports` (selected) | node | compatible=(none); status=(absent) |
| `/soc/audio_etm0/out-ports/port` (selected) | node | compatible=(none); status=(absent) |
| `/soc/audio_etm0/out-ports/port/endpoint` (selected) | node | compatible=(none); status=(absent) |
| `/soc/tpdm_lpass_lpi` (selected) | node | compatible=qcom,coresight-dummy; status=(absent) |
| `/soc/tpdm_lpass_lpi/out-ports` (selected) | node | compatible=(none); status=(absent) |
| `/soc/tpdm_lpass_lpi/out-ports/port` (selected) | node | compatible=(none); status=(absent) |
| `/soc/tpdm_lpass_lpi/out-ports/port/endpoint` (selected) | node | compatible=(none); status=(absent) |
| `/soc/lpass_stm` (selected) | node | compatible=qcom,coresight-dummy; status=(absent) |
| `/soc/lpass_stm/out-ports` (selected) | node | compatible=(none); status=(absent) |
| `/soc/lpass_stm/out-ports/port` (selected) | node | compatible=(none); status=(absent) |
| `/soc/lpass_stm/out-ports/port/endpoint` (selected) | node | compatible=(none); status=(absent) |
| `/soc/mem_dump/cpuss_reg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/mem_dump/etf_lpass` (selected) | node | compatible=(none); status=(absent) |
| `/soc/mem_dump/etflpass_reg` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,dma-heaps/qcom,display` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,dma-heaps/qcom,secure_cdsp` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,dma-heaps/qcom,audio_ml` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,dma-heaps/qcom,adsp` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,qupv3_1_geni_se@ac0000/i2c@a90000/goodix-berlin@5d` (selected) | node | compatible=goodix,gt9916; status=(absent); reg raw=0x5d |
| `/soc/qcom,qupv3_1_geni_se@ac0000/i2c@a90000/goodix-berlin@5d` | `interrupts` | `/soc/pinctrl@f000000` args=[0x19, 0x2008] |
| `/soc/qcom,qupv3_1_geni_se@ac0000/i2c@a90000/goodix-berlin@5d` | `goodix,reset-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000001800000000 |
| `/soc/qcom,qupv3_1_geni_se@ac0000/i2c@a90000/goodix-berlin@5d` | `goodix,irq-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000001900002008 |
| `/soc/qcom,qupv3_1_geni_se@ac0000/i2c@a90000/goodix-berlin@5d` | `avdd-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob14/regulator-pm-humu-l14` args=[] |
| `/soc/qcom,qupv3_1_geni_se@ac0000/i2c@a90000/goodix-berlin@5d` | `iovdd-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob12/regulator-pm-humu-l12` args=[] |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0` (selected) | node | compatible=st,spi; status=ok; reg raw=0x0 |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0` | `interrupts` | `/soc/pinctrl@f000000` args=[0x19, 0x2008] |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0` | `avdd-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldom6/regulator-pm8010m-l6` args=[] |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0` | `vdd-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob12/regulator-pm-humu-l12` args=[] |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0` | `fts,irq-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000001900002008 |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0` | `fts,reset-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000001800000000 |
| `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0/fts,cfg_0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/ssusb@a600000` (selected) | node | compatible=qcom,dwc-usb3-msm; status=(absent); reg raw=0xa600000 0x100000 0x1fc6000 0x4 |
| `/soc/ssusb@a600000` | `USB3_GDSC-supply` | `/soc/qcom,gdsc@139004` args=[] |
| `/soc/ssusb@a600000` | `clocks` | `/soc/clock-controller@100000` args=[0x9c] |
| `/soc/ssusb@a600000` | `clocks` | `/soc/clock-controller@100000` args=[0xb] |
| `/soc/ssusb@a600000` | `clocks` | `/soc/clock-controller@100000` args=[0x3] |
| `/soc/ssusb@a600000` | `clocks` | `/soc/clock-controller@100000` args=[0x9e] |
| `/soc/ssusb@a600000` | `clocks` | `/soc/clock-controller@100000` args=[0xa1] |
| `/soc/ssusb@a600000` | `resets` | `/soc/clock-controller@100000` args=[0x19] |
| `/soc/ssusb@a600000` | `interrupts-extended` | `/soc/interrupt-controller@17100000` args=[0x0, 0x82, 0x4] |
| `/soc/ssusb@a600000` | `interrupts-extended` | `/soc/interrupt-controller@b220000` args=[0xe, 0x1] |
| `/soc/ssusb@a600000` | `interrupts-extended` | `/soc/interrupt-controller@b220000` args=[0xf, 0x1] |
| `/soc/ssusb@a600000` | `interrupts-extended` | `/soc/interrupt-controller@b220000` args=[0x11, 0x4] |
| `/soc/ssusb@a600000` | `interconnects` | `/soc/interconnect@16e0000` args=[0x34] |
| `/soc/ssusb@a600000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/ssusb@a600000` | `interconnects` | `/soc/interconnect@16e0000` args=[0x34] |
| `/soc/ssusb@a600000` | `interconnects` | `/soc/interconnect@1600000` args=[0x212] |
| `/soc/ssusb@a600000` | `interconnects` | `/soc/interconnect@24100000` args=[0x2] |
| `/soc/ssusb@a600000` | `interconnects` | `/soc/interconnect@1600000` args=[0x226] |
| `/soc/ssusb@a600000/dwc3@a600000` (selected) | node | compatible=snps,dwc3; status=(absent); reg raw=0xa600000 0xd93c |
| `/soc/ssusb@a600000/dwc3@a600000` | `iommus` | `/soc/apps-smmu@15000000` args=[0x40, 0x0] |
| `/soc/ssusb@a600000/dwc3@a600000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x85, 0x4] |
| `/soc/ssusb@a600000/qcom,usbbam@a704000` (selected) | node | compatible=qcom,usb-bam-msm; status=(absent); reg raw=0xa704000 0x18000 |
| `/soc/ssusb@a600000/qcom,usbbam@a704000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x84, 0x4] |
| `/soc/ssusb@a600000/qcom,usbbam@a704000/qcom,pipe0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/ssusb@a600000/port` (selected) | node | compatible=(none); status=(absent) |
| `/soc/ssusb@a600000/port/endpoint` (selected) | node | compatible=(none); status=(absent) |
| `/soc/hsphy@88e3000` (selected) | node | compatible=qcom,usb-snps-eusb2-phy; status=(absent); reg raw=0x88e3000 0x154 0xc276000 0x4 |
| `/soc/hsphy@88e3000` | `vdd-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe1/regulator-pm-v6e-l1` args=[] |
| `/soc/hsphy@88e3000` | `vdda12-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe3/regulator-pm-v6e-l3` args=[] |
| `/soc/hsphy@88e3000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x1b] |
| `/soc/hsphy@88e3000` | `clocks` | `/soc/clock-controller@1fc0000` args=[0x4] |
| `/soc/hsphy@88e3000` | `resets` | `/soc/clock-controller@100000` args=[0x14] |
| `/soc/hsphy@88e3000` | `dummy-supply` | `/soc/qcom,spmi@c42d000/qcom,pm8550b@7/qcom,eusb2-repeater@fd00` args=[] |
| `/soc/ssphy@88e8000` (selected) | node | compatible=qcom,usb-ssphy-qmp-dp-combo; status=(absent); reg raw=0x88e8000 0x3000 |
| `/soc/ssphy@88e8000` | `vdd-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldof3/regulator-pm-v8-l3` args=[] |
| `/soc/ssphy@88e8000` | `core-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe3/regulator-pm-v6e-l3` args=[] |
| `/soc/ssphy@88e8000` | `usb3_dp_phy_gdsc-supply` | `/soc/qcom,gdsc@150018` args=[] |
| `/soc/ssphy@88e8000` | `clocks` | `/soc/clock-controller@100000` args=[0xa2] |
| `/soc/ssphy@88e8000` | `clocks` | `/soc/clock-controller@100000` args=[0xa5] |
| `/soc/ssphy@88e8000` | `clocks` | `/soc/clock-controller@100000` args=[0xa6] |
| `/soc/ssphy@88e8000` | `clocks` | `/soc/usb3_phy_wrapper_gcc_usb30_pipe_clk` args=[] |
| `/soc/ssphy@88e8000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x1b] |
| `/soc/ssphy@88e8000` | `clocks` | `/soc/clock-controller@1fc0000` args=[0x5] |
| `/soc/ssphy@88e8000` | `clocks` | `/soc/clock-controller@100000` args=[0xa4] |
| `/soc/ssphy@88e8000` | `resets` | `/soc/clock-controller@100000` args=[0x1a] |
| `/soc/ssphy@88e8000` | `resets` | `/soc/clock-controller@100000` args=[0x1c] |
| `/soc/usb_audio_qmi_dev` (selected) | node | compatible=qcom,usb-audio-qmi-dev; status=(absent) |
| `/soc/usb_audio_qmi_dev` | `iommus` | `/soc/apps-smmu@15000000` args=[0x100b, 0x0] |
| `/soc/qcom,cvp@ab00000/qcom,msm-cvp,mem_cdsp` (selected) | node | compatible=qcom,msm-cvp,mem-cdsp; status=(absent) |
| `/soc/qmi-tmd-devices/cdsp` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qmi-tmd-devices/cdsp/cdsp` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qmi-tmd-devices/cdsp/cdsp_hw` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,userspace-cdev/display-fps` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,msm-stub-codec` (selected) | node | compatible=qcom,msm-stub-codec; status=(absent) |
| `/soc/qcom,audio-pkt-core-platform` (selected) | node | compatible=qcom,audio-pkt-core-platform; status=(absent) |
| `/soc/qcom,msm-adsp-loader` (selected) | node | compatible=qcom,adsp-loader; status=ok |
| `/soc/qcom,msm-adsp-notify` (selected) | node | compatible=qcom,adsp-notify; status=ok |
| `/soc/spf_core_platform/qcom,msm-audio-ion` (selected) | node | compatible=qcom,msm-audio-ion; status=(absent) |
| `/soc/spf_core_platform/qcom,msm-audio-ion` | `iommus` | `/soc/apps-smmu@15000000` args=[0x1001, 0x80] |
| `/soc/spf_core_platform/qcom,msm-audio-ion` | `iommus` | `/soc/apps-smmu@15000000` args=[0x1061, 0x0] |
| `/soc/spf_core_platform/qcom,msm-audio-ion-cma` (selected) | node | compatible=qcom,msm-audio-ion-cma; status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_clk_pin` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_clk_pin/wsa_swr_clk_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_clk_pin/wsa_swr_clk_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_clk_pin/wsa_swr_clk_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_clk_pin/wsa_swr_clk_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_clk_pin/wsa_swr_clk_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_clk_pin/wsa_swr_clk_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_data_pin` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_data_pin/wsa_swr_data_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_data_pin/wsa_swr_data_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_data_pin/wsa_swr_data_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_data_pin/wsa_swr_data_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_data_pin/wsa_swr_data_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa_swr_data_pin/wsa_swr_data_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_clk_pin` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_clk_pin/wsa2_swr_clk_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_clk_pin/wsa2_swr_clk_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_clk_pin/wsa2_swr_clk_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_clk_pin/wsa2_swr_clk_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_clk_pin/wsa2_swr_clk_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_clk_pin/wsa2_swr_clk_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_data_pin` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_data_pin/wsa2_swr_data_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_data_pin/wsa2_swr_data_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_data_pin/wsa2_swr_data_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_data_pin/wsa2_swr_data_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_data_pin/wsa2_swr_data_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/wsa2_swr_data_pin/wsa2_swr_data_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_clk_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_clk_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_clk_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_clk_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_clk_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_clk_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data0_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data0_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data0_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data0_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data0_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data0_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data1_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data1_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data1_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data1_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data1_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data1_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data2_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data2_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data2_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data2_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data2_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/tx_swr_data2_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_clk_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_clk_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_clk_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_clk_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_clk_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_clk_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data1_sleep` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data1_sleep/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data1_sleep/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data1_active` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data1_active/mux` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpi_pinctrl@6E80000/rx_swr_data1_active/config` (selected) | node | compatible=(none); status=(absent) |
| `/soc/spf_core_platform/lpass-cdc` (selected) | node | compatible=qcom,lpass-cdc; status=(absent) |
| `/soc/spf_core_platform/lpass-cdc` | `clocks` | `/soc/vote_lpass_core_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc` | `clocks` | `/soc/vote_lpass_audio_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` (selected) | node | compatible=qcom,lpass-cdc-clk-rsc-mngr; status=(absent) |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` | `clocks` | `/soc/tx_core_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` | `clocks` | `/soc/rx_core_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` | `clocks` | `/soc/wsa_core_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` | `clocks` | `/soc/wsa2_core_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` | `clocks` | `/soc/rx_core_tx_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` | `clocks` | `/soc/wsa_core_tx_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` | `clocks` | `/soc/wsa2_core_tx_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/lpass-cdc-clk-rsc-mngr` | `clocks` | `/soc/va_core_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000` (selected) | node | compatible=qcom,lpass-cdc-va-macro; status=(absent); reg raw=0x6d44000 0x0 |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000` | `qcom,va-swr-gpios` | UNDECODED vendor property (binding required), raw=0x000006b7 |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000` | `qcom,is-used-swr-gpio` | UNDECODED vendor property (binding required), raw=0x00000001 |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000` | `clocks` | `/soc/vote_lpass_audio_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master` (selected) | node | compatible=qcom,swr-mstr; status=(absent) |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1f0, 0x4] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x208, 0x4] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master` | `clocks` | `/soc/vote_lpass_core_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master` | `clocks` | `/soc/vote_lpass_audio_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/wcd938x-tx-slave` (selected) | node | compatible=qcom,wcd938x-slave; status=(absent); reg raw=0xd 0x1170223 |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/dmic_swr@58350223` (selected) | node | compatible=qcom,swr-dmic; status=disabled; reg raw=0x8 0x58350223 |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/dmic_swr@58350223` | `qcom,swr-dmic-supply` | `/idle-states/silver-c4` args=[] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/dmic_swr@58350222` (selected) | node | compatible=qcom,swr-dmic; status=disabled; reg raw=0x8 0x58350222 |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/dmic_swr@58350222` | `qcom,swr-dmic-supply` | `/soc/interrupt-controller@17100000` args=[] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/dmic_swr@58350221` (selected) | node | compatible=qcom,swr-dmic; status=disabled; reg raw=0x8 0x58350221 |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/dmic_swr@58350221` | `qcom,swr-dmic-supply` | `/soc/interrupt-controller@17100000` args=[] |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/dmic_swr@58350220` (selected) | node | compatible=qcom,swr-dmic; status=disabled; reg raw=0x8 0x58350220 |
| `/soc/spf_core_platform/lpass-cdc/va-macro@6D44000/va_swr_master/dmic_swr@58350220` | `qcom,swr-dmic-supply` | `/idle-states/silver-c4` args=[] |
| `/soc/spf_core_platform/lpass-cdc/tx-macro@6AE0000` (selected) | node | compatible=qcom,lpass-cdc-tx-macro; status=(absent); reg raw=0x6ae0000 0x0 |
| `/soc/spf_core_platform/lpass-cdc/tx-macro@6AE0000` | `qcom,is-used-swr-gpio` | UNDECODED vendor property (binding required), raw=0x00000000 |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000` (selected) | node | compatible=qcom,lpass-cdc-rx-macro; status=(absent); reg raw=0x6ac0000 0x0 |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000` | `clocks` | `/soc/rx_mclk2_2x_clk` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000` | `qcom,rx-swr-gpios` | UNDECODED vendor property (binding required), raw=0x000006b9 |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000/rx_swr_master` (selected) | node | compatible=qcom,swr-mstr; status=(absent) |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000/rx_swr_master` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x9b, 0x4] |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000/rx_swr_master` | `clocks` | `/soc/vote_lpass_core_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000/rx_swr_master` | `clocks` | `/soc/vote_lpass_audio_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000/rx_swr_master/swr_haptics@f0170220` (selected) | node | compatible=qcom,pm8550b-swr-haptics; status=(absent); reg raw=0x2 0xf0170220 |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000/rx_swr_master/swr_haptics@f0170220` | `swr-slave-supply` | `/soc/qcom,spmi@c42d000/qcom,pm8550b@7/qcom,hv-haptics@f000/qcom,hap-swr-slave-reg` args=[] |
| `/soc/spf_core_platform/lpass-cdc/rx-macro@6AC0000/rx_swr_master/wcd938x-rx-slave` (selected) | node | compatible=qcom,wcd938x-slave; status=(absent); reg raw=0xd 0x1170224 |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000` (selected) | node | compatible=qcom,lpass-cdc-wsa-macro; status=disabled; reg raw=0x6b00000 0x0 |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000` | `qcom,wsa-swr-gpios` | UNDECODED vendor property (binding required), raw=0x000006bb |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master` (selected) | node | compatible=qcom,swr-mstr; status=(absent) |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xaa, 0x4] |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master` | `clocks` | `/soc/vote_lpass_core_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master` | `clocks` | `/soc/vote_lpass_audio_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master/wsa884x@02170220` (selected) | node | compatible=qcom,wsa884x; status=disabled; reg raw=0x4 0x2170220 |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master/wsa884x@02170220` | `cdc-vdd-1p8-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` args=[] |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master/wsa884x@02170221` (selected) | node | compatible=qcom,wsa884x; status=disabled; reg raw=0x4 0x2170221 |
| `/soc/spf_core_platform/lpass-cdc/wsa-macro@6B00000/wsa_swr_master/wsa884x@02170221` | `cdc-vdd-1p8-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` args=[] |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000` (selected) | node | compatible=qcom,lpass-cdc-wsa2-macro; status=disabled; reg raw=0x6aa0000 0x0 |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000` | `qcom,wsa2-swr-gpios` | UNDECODED vendor property (binding required), raw=0x000006bf |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master` (selected) | node | compatible=qcom,swr-mstr; status=(absent) |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xab, 0x4] |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master` | `clocks` | `/soc/vote_lpass_core_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master` | `clocks` | `/soc/vote_lpass_audio_hw` args=[0x0] |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master/wsa884x@02170220` (selected) | node | compatible=qcom,wsa884x_2; status=disabled; reg raw=0x4 0x2170220 |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master/wsa884x@02170220` | `cdc-vdd-1p8-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` args=[] |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master/wsa884x@02170221` (selected) | node | compatible=qcom,wsa884x_2; status=disabled; reg raw=0x4 0x2170221 |
| `/soc/spf_core_platform/lpass-cdc/wsa2-macro@6AA0000/wsa2_swr_master/wsa884x@02170221` | `cdc-vdd-1p8-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` args=[] |
| `/soc/spf_core_platform/lpass-cdc/wcd938x-codec` (selected) | node | compatible=qcom,wcd938x-codec; status=(absent) |
| `/soc/spf_core_platform/lpass-cdc/wcd938x-codec` | `cdc-vdd-mic-bias-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-bobb1/regulator-pm-humu-bob1` args=[] |
| `/soc/spf_core_platform/lpass-cdc/wcd938x-codec` | `cdc-vdd-buck-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` args=[] |
| `/soc/spf_core_platform/lpass-cdc/wcd938x-codec` | `cdc-vddio-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` args=[] |
| `/soc/spf_core_platform/lpass-cdc/wcd938x-codec` | `cdc-vdd-rxtx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` args=[] |
| `/soc/spf_core_platform/sound` (selected) | node | compatible=qcom,kalama-asoc-snd; status=(absent) |
| `/soc/spf_core_platform/sound` | `clocks` | `/soc/vote_lpass_audio_hw` args=[0x0] |
| `/soc/spf_core_platform/sound` | `qcom,sec-mi2s-gpios` | UNDECODED vendor property (binding required), raw=0x000006cb |
| `/soc/spf_core_platform/sound` | `qcom,uart-audio-sw-gpio` | UNDECODED vendor property (binding required), raw=0x000006ca |
| `/soc/spf_core_platform/sound` | `qcom,cdc-dmic45-gpios` | UNDECODED vendor property (binding required), raw=0x000006c6 |
| `/soc/spf_core_platform/sound` | `qcom,cdc-dmic23-gpios` | UNDECODED vendor property (binding required), raw=0x000006c5 |
| `/soc/spf_core_platform/sound` | `qcom,cdc-dmic01-gpios` | UNDECODED vendor property (binding required), raw=0x000006c4 |
| `/soc/spf_core_platform/wsa_swr_clk_data_pinctrl` (selected) | node | compatible=qcom,msm-cdc-pinctrl; status=disabled |
| `/soc/spf_core_platform/wsa_swr_clk_data_pinctrl` | `qcom,lpi-gpios` | UNDECODED vendor property (binding required), raw=0x |
| `/soc/spf_core_platform/wsa2_swr_clk_data_pinctrl` (selected) | node | compatible=qcom,msm-cdc-pinctrl; status=disabled |
| `/soc/spf_core_platform/wsa2_swr_clk_data_pinctrl` | `qcom,lpi-gpios` | UNDECODED vendor property (binding required), raw=0x |
| `/soc/spf_core_platform/rx_swr_clk_data_pinctrl` (selected) | node | compatible=qcom,msm-cdc-pinctrl; status=(absent) |
| `/soc/spf_core_platform/rx_swr_clk_data_pinctrl` | `qcom,lpi-gpios` | UNDECODED vendor property (binding required), raw=0x |
| `/soc/spf_core_platform/tx_swr_clk_data_pinctrl` (selected) | node | compatible=qcom,msm-cdc-pinctrl; status=(absent) |
| `/soc/spf_core_platform/tx_swr_clk_data_pinctrl` | `qcom,lpi-gpios` | UNDECODED vendor property (binding required), raw=0x |
| `/soc/vote_lpass_core_hw` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/vote_lpass_audio_hw` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/qcom,kgsl-iommu@3da0000` (selected) | node | compatible=qcom,kgsl-smmu-v2; status=(absent); reg raw=0x3da0000 0x40000 |
| `/soc/qcom,kgsl-iommu@3da0000` | `vddcx-supply` | `/soc/qcom,gdsc@3d99108` args=[] |
| `/soc/qcom,kgsl-iommu@3da0000/gfx3d_user` (selected) | node | compatible=qcom,smmu-kgsl-cb; status=(absent) |
| `/soc/qcom,kgsl-iommu@3da0000/gfx3d_user` | `iommus` | `/soc/kgsl-smmu@3da0000` args=[0x0, 0x0] |
| `/soc/qcom,kgsl-iommu@3da0000/gfx3d_lpac` (selected) | node | compatible=qcom,smmu-kgsl-cb; status=(absent) |
| `/soc/qcom,kgsl-iommu@3da0000/gfx3d_lpac` | `iommus` | `/soc/kgsl-smmu@3da0000` args=[0x1, 0x0] |
| `/soc/qcom,kgsl-iommu@3da0000/gfx3d_secure` (selected) | node | compatible=qcom,smmu-kgsl-cb; status=(absent) |
| `/soc/qcom,kgsl-iommu@3da0000/gfx3d_secure` | `iommus` | `/soc/kgsl-smmu@3da0000` args=[0x2, 0x0] |
| `/soc/qcom,gpu-coresight-cx` (selected) | node | compatible=qcom,gpu-coresight-cx; status=(absent) |
| `/soc/qcom,gpu-coresight-cx/out-ports` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,gpu-coresight-cx/out-ports/port` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,gpu-coresight-cx/out-ports/port/endpoint` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,gpu-coresight-gx` (selected) | node | compatible=qcom,gpu-coresight-gx; status=(absent) |
| `/soc/qcom,gpu-coresight-gx/out-ports` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,gpu-coresight-gx/out-ports/port` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,gpu-coresight-gx/out-ports/port/endpoint` (selected) | node | compatible=(none); status=(absent) |
| `/soc/dump_display_region@a4a80000` (selected) | node | compatible=xiaomi,dump_display; status=(absent); reg raw=0xa4a80000 0x800 |
| `/soc/xiaomi_touch` (selected) | node | compatible=xiaomi-touch; status=ok |
| `/soc/fingerprint_goodix` (selected) | node | compatible=goodix,fingerprint; status=ok |
| `/soc/fingerprint_goodix` | `l11c_vdd-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob9/regulator-pm-humu-l9` args=[] |
| `/soc/qcom,mdss_mdp@ae00000` (selected) | node | compatible=qcom,sde-kms; status=(absent); reg raw=0xae00000 0x84000 0xaeb0000 0x2008 0xaeac000 0x800 0x400000 0x1000 |
| `/soc/qcom,mdss_mdp@ae00000` | `interconnects` | `/soc/interconnect@1780000` args=[0x14] |
| `/soc/qcom,mdss_mdp@ae00000` | `interconnects` | `/soc/interconnect@24100000` args=[0x22e] |
| `/soc/qcom,mdss_mdp@ae00000` | `interconnects` | `/soc/interconnect@1` args=[0x3] |
| `/soc/qcom,mdss_mdp@ae00000` | `interconnects` | `/soc/interconnect@1` args=[0x200] |
| `/soc/qcom,mdss_mdp@ae00000` | `interconnects` | `/soc/interconnect@24100000` args=[0x2] |
| `/soc/qcom,mdss_mdp@ae00000` | `interconnects` | `/soc/interconnect@1600000` args=[0x20e] |
| `/soc/qcom,mdss_mdp@ae00000` | `mmcx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mmcxlvl/regulator-pm-v6e-s1-level` args=[] |
| `/soc/qcom,mdss_mdp@ae00000` | `clocks` | `/soc/clock-controller@100000` args=[0xf] |
| `/soc/qcom,mdss_mdp@ae00000` | `clocks` | `/soc/clock-controller@100000` args=[0x10] |
| `/soc/qcom,mdss_mdp@ae00000` | `clocks` | `/soc/clock-controller@af00000` args=[0x2] |
| `/soc/qcom,mdss_mdp@ae00000` | `clocks` | `/soc/clock-controller@af00000` args=[0x3d] |
| `/soc/qcom,mdss_mdp@ae00000` | `clocks` | `/soc/clock-controller@af00000` args=[0x3e] |
| `/soc/qcom,mdss_mdp@ae00000` | `clocks` | `/soc/clock-controller@af00000` args=[0x49] |
| `/soc/qcom,mdss_mdp@ae00000` | `clocks` | `/soc/clock-controller@af00000` args=[0x40] |
| `/soc/qcom,mdss_mdp@ae00000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x53, 0x4] |
| `/soc/qcom,mdss_mdp@ae00000/qcom,sde-sspp-vig-blocks` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,sde-sspp-vig-blocks/vcm@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,sde-sspp-vig-blocks/vcm@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,sde-sspp-dma-blocks` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,sde-sspp-dma-blocks/dgm@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,sde-sspp-dma-blocks/dgm@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,sde-dspp-blocks` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,platform-supply-entries` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,platform-supply-entries/qcom,platform-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_4k_dsc_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_4k_dsc_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_4k_dsc_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_4k_dsc_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_4k_dsc_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_4k_dsc_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qhd_plus_dsc_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qhd_plus_dsc_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qhd_plus_dsc_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qhd_plus_dsc_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qhd_plus_dsc_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qhd_plus_dsc_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qhd_plus_dsc_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_cmd/qcom,mdss-dsi-display-timings/timing@3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_cmd/qcom,mdss-dsi-display-timings/timing@4` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_cmd/qcom,mdss-dsi-display-timings/timing@5` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_qsync_wqhd_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_1080p_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_1080p_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sharp_1080p_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_truly_wqxga_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_truly_wqxga_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_truly_wqxga_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_wqxga_video_truly` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_wqxga_video_truly/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_wqxga_video_truly/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35695b_truly_fhd_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35695b_truly_fhd_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35695b_truly_fhd_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cphy_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cphy_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cphy_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cphy_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cphy_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cphy_cmd/qcom,mdss-dsi-display-timings/timing@3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_video` | `qcom,platform-reset-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000008500000000 |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_144hz_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_cphy_144hz_vid` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_cphy_144hz_vid/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_cphy_144hz_vid/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_120hz_cphy_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_120hz_cphy_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_120hz_cphy_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_120hz_cphy_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_120hz_cphy_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_sync_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_sync_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_sync_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_visionox_r66451_fhd_plus_sync_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_90hz_cphy_nodsc_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_90hz_cphy_nodsc_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_90hz_cphy_nodsc_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_ext_bridge_1080p` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_ext_bridge_1080p/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_ext_bridge_1080p/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@4` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@5` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@6` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@7` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@8` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@9` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@10` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@11` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@12` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_cmd/qcom,mdss-dsi-display-timings/timing@13` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_375_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@4` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@5` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@6` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@7` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@8` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@9` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@10` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_dsc_10b_cmd/qcom,mdss-dsi-display-timings/timing@11` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_cmd/qcom,mdss-dsi-display-timings/timing@3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_cmd/qcom,mdss-dsi-display-timings/timing@4` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@4` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@5` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@6` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@7` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@8` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@9` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@10` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@11` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@12` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@13` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@14` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@15` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@16` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_dual_sim_dsc_375_cmd/qcom,mdss-dsi-display-timings/timing@17` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_sec_hd_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_sec_hd_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sim_sec_hd_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_cmd_sim_panel_au` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_cmd_sim_panel_au/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_cmd_sim_panel_au/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sec_sim_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sec_sim_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_sec_sim_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_truly_sl_wqxga_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_truly_sl_wqxga_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35597_truly_sl_wqxga_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_90hz_cphy_nodsc_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_90hz_cphy_nodsc_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_r66451_fhd_plus_90hz_cphy_nodsc_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35695b_truly_fhd_sl_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35695b_truly_fhd_sl_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_nt35695b_truly_fhd_sl_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_cmd` | `qcom,platform-reset-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000008500000000 |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_cmd/qcom,mdss-dsi-display-timings/timing@1` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_cmd/qcom,mdss-dsi-display-timings/timing@2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_cmd/qcom,mdss-dsi-display-timings/timing@3` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_vid` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_vid/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_fhd_plus_vid/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_qsync_fhd_plus_144hz_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_qsync_fhd_plus_144hz_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_qsync_fhd_plus_144hz_cmd/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_qsync_fhd_plus_144hz_video` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_qsync_fhd_plus_144hz_video/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_vtdr6130_qsync_fhd_plus_144hz_video/qcom,mdss-dsi-display-timings/timing@0` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd` | `qcom,platform-reset-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000008500000000 |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd` | `mi,esd-err-irq-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000003100002008 |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_60hz_index_00` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_120hz_index_01` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_40hz_index_02` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_30hz_index_03` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_24hz_index_04` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_10hz_index_05` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_1hz_index_06` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_ddic_auto_minfps_1hz_index_07` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_ddic_auto_minfps_1hz_index_08` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_ddic_qsync_index_9` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_ddic_qsync_index_10` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd` | `qcom,platform-reset-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000000000000000 |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd` | `mi,esd-err-irq-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000007400002004 |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd/qcom,mdss-dsi-display-timings` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_60hz_index_00` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_120hz_index_01` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_90hz_index_02` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_30hz_index_03` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_10hz_index_04` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_mdp@ae00000/qcom,mdss_dsi_m2a_42_02_0b_dsc_cmd/qcom,mdss-dsi-display-timings/timing@wqhd_1hz_index_05` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` (selected) | node | compatible=qcom,dsi-ctrl-hw-v2.7; status=(absent); reg raw=0xae94000 0x1000 0xaf0f000 0x4 0xae36000 0x300 |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `clocks` | `/soc/clock-controller@af00000` args=[0x4] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `clocks` | `/soc/clock-controller@af00000` args=[0x5] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `clocks` | `/soc/clock-controller@af00000` args=[0x7] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `clocks` | `/soc/clock-controller@af00000` args=[0x42] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `clocks` | `/soc/clock-controller@af00000` args=[0x43] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `clocks` | `/soc/clock-controller@af00000` args=[0x38] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x0] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `vdda-1p2-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe3/regulator-pm-v6e-l3` args=[] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `interrupts` | `/soc/qcom,mdss_mdp@ae00000` args=[0x4] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000` | `interrupts` | `/soc/qcom,mdss_mdp@ae00000` args=[0x0] |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000/qcom,ctrl-supply-entries` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_dsi_ctrl0@ae94000/qcom,ctrl-supply-entries/qcom,ctrl-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` (selected) | node | compatible=qcom,dsi-ctrl-hw-v2.7; status=(absent); reg raw=0xae96000 0x1000 0xaf0f000 0x4 0xae37000 0x300 |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `clocks` | `/soc/clock-controller@af00000` args=[0x8] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `clocks` | `/soc/clock-controller@af00000` args=[0x9] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `clocks` | `/soc/clock-controller@af00000` args=[0xb] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `clocks` | `/soc/clock-controller@af00000` args=[0x44] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `clocks` | `/soc/clock-controller@af00000` args=[0x45] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `clocks` | `/soc/clock-controller@af00000` args=[0x3a] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x0] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `vdda-1p2-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe3/regulator-pm-v6e-l3` args=[] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `interrupts` | `/soc/qcom,mdss_mdp@ae00000` args=[0x5] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000` | `interrupts` | `/soc/qcom,mdss_mdp@ae00000` args=[0x0] |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000/qcom,ctrl-supply-entries` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_dsi_ctrl1@ae96000/qcom,ctrl-supply-entries/qcom,ctrl-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,mdss_dsi_phy0@ae95500` (selected) | node | compatible=qcom,dsi-phy-v5.2; status=(absent); reg raw=0xae95000 0xa00 0xae95500 0x400 0xae94200 0xa0 |
| `/soc/qcom,mdss_dsi_phy0@ae95500` | `vdda-0p9-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe1/regulator-pm-v6e-l1` args=[] |
| `/soc/qcom,mdss_dsi_phy0@ae95500/qcom,phy-supply-entries` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_dsi_phy0@ae95500/qcom,phy-supply-entries/qcom,phy-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,mdss_dsi_phy1@ae97500` (selected) | node | compatible=qcom,dsi-phy-v5.2; status=(absent); reg raw=0xae97000 0xa00 0xae97500 0x400 0xae96200 0xa0 |
| `/soc/qcom,mdss_dsi_phy1@ae97500` | `vdda-0p9-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe1/regulator-pm-v6e-l1` args=[] |
| `/soc/qcom,mdss_dsi_phy1@ae97500/qcom,phy-supply-entries` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,mdss_dsi_phy1@ae97500/qcom,phy-supply-entries/qcom,phy-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,msm-ext-disp/qcom,msm-ext-disp-audio-codec-rx` (selected) | node | compatible=qcom,msm-ext-disp-audio-codec-rx; status=(absent) |
| `/soc/qcom,dp_display@ae90000` (selected) | node | compatible=qcom,dp-display; status=disabled; reg raw=0xae90000 0xfc 0xae90200 0xc0 0xae90400 0x770 0xae91000 0x98 0x88eaa00 0x200 0x88ea200 0x200 0x88ea600 0x200 0x88ea000 0x200 0x88e8000 0x20 0xaee1000 0x34 0xae91400 0x98 0xaf09000 0x14 |
| `/soc/qcom,dp_display@ae90000` | `dp_phy_gdsc-supply` | `/soc/qcom,gdsc@150018` args=[] |
| `/soc/qcom,dp_display@ae90000` | `vdd_mx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxlvl/regulator-pm-v6e-s3-level` args=[] |
| `/soc/qcom,dp_display@ae90000` | `vdda_usb-0p9-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe1/regulator-pm-v6e-l1` args=[] |
| `/soc/qcom,dp_display@ae90000` | `vdda-0p9-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldof3/regulator-pm-v8-l3` args=[] |
| `/soc/qcom,dp_display@ae90000` | `vdda-1p2-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe3/regulator-pm-v6e-l3` args=[] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@af00000` args=[0xc] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x0] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@1fc0000` args=[0x5] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@100000` args=[0xa5] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@af00000` args=[0xf] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@af00000` args=[0x10] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@af00000` args=[0x12] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@af00000` args=[0x14] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/qcom,dp_display@ae90000` args=[0x1] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@af00000` args=[0x16] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@af00000` args=[0x13] |
| `/soc/qcom,dp_display@ae90000` | `clocks` | `/soc/clock-controller@af00000` args=[0x15] |
| `/soc/qcom,dp_display@ae90000` | `interrupts` | `/soc/qcom,mdss_mdp@ae00000` args=[0xc] |
| `/soc/qcom,dp_display@ae90000` | `interrupts` | `/soc/qcom,mdss_mdp@ae00000` args=[0x0] |
| `/soc/qcom,dp_display@ae90000/qcom,ctrl-supply-entries` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,dp_display@ae90000/qcom,ctrl-supply-entries/qcom,ctrl-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,dp_display@ae90000/qcom,phy-supply-entries` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,dp_display@ae90000/qcom,phy-supply-entries/qcom,phy-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/qcom,dp_display@ae90000/qcom,phy-supply-entries/qcom,phy-supply-entry@1` (selected) | node | compatible=(none); status=(absent); reg raw=0x1 |
| `/soc/qcom,dp_display@ae90000/qcom,pll-supply-entries` (selected) | node | compatible=(none); status=(absent) |
| `/soc/qcom,dp_display@ae90000/qcom,pll-supply-entries/qcom,pll-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/dsi_panel_pwr_supply_sim` (selected) | node | compatible=(none); status=(absent) |
| `/soc/dsi_panel_pwr_supply_sim/qcom,panel-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/dsi_panel_pwr_supply` (selected) | node | compatible=(none); status=(absent) |
| `/soc/dsi_panel_pwr_supply/qcom,panel-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/dsi_panel_pwr_supply/qcom,panel-supply-entry@1` (selected) | node | compatible=(none); status=(absent); reg raw=0x1 |
| `/soc/dsi_panel_pwr_supply/qcom,panel-supply-entry@2` (selected) | node | compatible=(none); status=(absent); reg raw=0x2 |
| `/soc/dsi_panel_pwr_supply_avdd` (selected) | node | compatible=(none); status=(absent) |
| `/soc/dsi_panel_pwr_supply_avdd/qcom,panel-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/dsi_panel_pwr_supply_avdd/qcom,panel-supply-entry@1` (selected) | node | compatible=(none); status=(absent); reg raw=0x1 |
| `/soc/qcom,dsi-display-primary` (selected) | node | compatible=qcom,dsi-display; status=(absent) |
| `/soc/qcom,dsi-display-primary` | `vddd-supply` | `/soc/display_panel_vddd` args=[] |
| `/soc/qcom,dsi-display-primary` | `vci-supply` | `/soc/display_panel_vci` args=[] |
| `/soc/qcom,dsi-display-primary` | `vddio-supply` | `/soc/display_panel_vddio` args=[] |
| `/soc/qcom,dsi-display-primary` | `clocks` | `/soc/qcom,mdss_dsi_phy0@ae95500` args=[0x0] |
| `/soc/qcom,dsi-display-primary` | `clocks` | `/soc/qcom,mdss_dsi_phy0@ae95500` args=[0x1] |
| `/soc/qcom,dsi-display-primary` | `clocks` | `/soc/qcom,mdss_dsi_phy1@ae97500` args=[0x2] |
| `/soc/qcom,dsi-display-primary` | `clocks` | `/soc/qcom,mdss_dsi_phy1@ae97500` args=[0x3] |
| `/soc/qcom,dsi-display-primary` | `clocks` | `/soc/clock-controller@af00000` args=[0x3d] |
| `/soc/qcom,dsi-display-primary` | `qcom,platform-te-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000005600000000 |
| `/soc/qcom,dsi-display-secondary` (selected) | node | compatible=qcom,dsi-display; status=disabled |
| `/soc/qcom,dsi-display-secondary` | `vci-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob13/regulator-pm-humu-l13` args=[] |
| `/soc/qcom,dsi-display-secondary` | `vddio-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob12/regulator-pm-humu-l12` args=[] |
| `/soc/qcom,dsi-display-secondary` | `clocks` | `/soc/qcom,mdss_dsi_phy0@ae95500` args=[0x0] |
| `/soc/qcom,dsi-display-secondary` | `clocks` | `/soc/qcom,mdss_dsi_phy0@ae95500` args=[0x1] |
| `/soc/qcom,dsi-display-secondary` | `clocks` | `/soc/qcom,mdss_dsi_phy1@ae97500` args=[0x2] |
| `/soc/qcom,dsi-display-secondary` | `clocks` | `/soc/qcom,mdss_dsi_phy1@ae97500` args=[0x3] |
| `/soc/qcom,dsi-display-secondary` | `clocks` | `/soc/clock-controller@af00000` args=[0x3d] |
| `/soc/qcom,dsi-display-secondary` | `qcom,platform-te-gpio` | UNDECODED vendor property (binding required), raw=0x000000790000005700000000 |
| `/soc/qcom,wb-display@1` (selected) | node | compatible=qcom,wb-display; status=(absent) |
| `/soc/qcom,wb-display@2` (selected) | node | compatible=qcom,wb-display; status=(absent) |
| `/soc/display_panel_vci` (selected) | node | compatible=regulator-fixed; status=(absent) |
| `/soc/display_panel_vddio` (selected) | node | compatible=regulator-fixed; status=(absent) |
| `/soc/display_panel_vddd` (selected) | node | compatible=regulator-fixed; status=(absent) |
| `/soc/dsi_panel_pwr_supply_M2` (selected) | node | compatible=(none); status=(absent) |
| `/soc/dsi_panel_pwr_supply_M2/qcom,panel-supply-entry@0` (selected) | node | compatible=(none); status=(absent); reg raw=0x0 |
| `/soc/dsi_panel_pwr_supply_M2/qcom,panel-supply-entry@1` (selected) | node | compatible=(none); status=(absent); reg raw=0x1 |
| `/soc/dsi_panel_pwr_supply_M2/qcom,panel-supply-entry@2` (selected) | node | compatible=(none); status=(absent); reg raw=0x2 |
| `/soc/va_core_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/wsa_core_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/wsa2_core_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/rx_core_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/rx_core_tx_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/tx_core_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/wsa_core_tx_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/wsa2_core_tx_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/rx_mclk2_2x_clk` (selected) | node | compatible=qcom,audio-ref-clk; status=(absent) |
| `/soc/psci/cpu-pd0` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cpu-pd0` | `power-domains` | `/soc/psci/cluster-pd` args=[] |
| `/soc/psci/cpu-pd1` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cpu-pd1` | `power-domains` | `/soc/psci/cluster-pd` args=[] |
| `/soc/psci/cpu-pd2` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cpu-pd2` | `power-domains` | `/soc/psci/cluster-pd` args=[] |
| `/soc/psci/cpu-pd3` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cpu-pd3` | `power-domains` | `/soc/psci/cluster-pd` args=[] |
| `/soc/psci/cpu-pd4` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cpu-pd4` | `power-domains` | `/soc/psci/cluster-pd` args=[] |
| `/soc/psci/cpu-pd5` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cpu-pd5` | `power-domains` | `/soc/psci/cluster-pd` args=[] |
| `/soc/psci/cpu-pd6` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cpu-pd6` | `power-domains` | `/soc/psci/cluster-pd` args=[] |
| `/soc/psci/cpu-pd7` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cpu-pd7` | `power-domains` | `/soc/psci/cluster-pd` args=[] |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-cxlvl/regulator-pm-v6e-s6-level` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxlvl/regulator-pm-v6e-s3-level` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxclvl/regulator-pm-v8-s5-level` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/clock-controller` (provider) | node | compatible=qcom,kalama-rpmh-clk; status=(absent) |
| `/soc/clock-controller@100000` (provider) | node | compatible=qcom,kalama-gcc-v2, syscon; status=(absent); reg raw=0x100000 0x1f4200 |
| `/soc/clock-controller@100000` | `vdd_cx-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-cxlvl/regulator-pm-v6e-s6-level` args=[] |
| `/soc/clock-controller@100000` | `vdd_mxa-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxlvl/regulator-pm-v6e-s3-level` args=[] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x0] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/pcie_0_pipe_clk` args=[] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/pcie_1_phy_aux_clk` args=[] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/pcie_1_pipe_clk` args=[] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/clocks/sleep_clk` args=[] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/ufs_phy_rx_symbol_0_clk` args=[] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/ufs_phy_rx_symbol_1_clk` args=[] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/ufs_phy_tx_symbol_0_clk` args=[] |
| `/soc/clock-controller@100000` | `clocks` | `/soc/usb3_phy_wrapper_gcc_usb30_pipe_clk` args=[] |
| `/soc/clock-controller@1fc0000` (provider) | node | compatible=qcom,kalama-tcsrcc, syscon; status=(absent); reg raw=0x1fc0000 0x30000 |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldod1/regulator-pm-v6d-l1` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe3/regulator-pm-v6e-l3` (provider) | node | compatible=(none); status=(absent) |
| `/soc/qcom,gdsc@19e000` (provider) | node | compatible=qcom,gdsc; status=ok; reg raw=0x19e000 0x4 |
| `/soc/qcom,gdsc@19e000` | `clocks` | `/soc/clock-controller@100000` args=[0x0] |
| `/soc/qcom,gdsc@19e000` | `parent-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxlvl/regulator-pm-v6e-s3-level` args=[] |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldoe1/regulator-pm-v6e-l1` (provider) | node | compatible=(none); status=(absent) |
| `/soc/interrupt-controller@17100000` (provider) | node | compatible=arm,gic-v3; status=(absent); reg raw=0x17100000 0x10000 0x17180000 0x200000 |
| `/soc/interrupt-controller@17100000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x1, 0x9, 0x4] |
| `/soc/interconnect@16e0000` (provider) | node | compatible=qcom,kalama-aggre1_noc; status=(absent); reg raw=0x16e0000 0x14400 |
| `/soc/interconnect@16e0000` | `clocks` | `/soc/clock-controller@100000` args=[0x1] |
| `/soc/interconnect@16e0000` | `clocks` | `/soc/clock-controller@100000` args=[0x3] |
| `/soc/interconnect@1` (provider) | node | compatible=qcom,kalama-mc_virt; status=(absent) |
| `/soc/interconnect@24100000` (provider) | node | compatible=qcom,kalama-gem_noc; status=(absent); reg raw=0x24100000 0xbb800 |
| `/soc/interconnect@1600000` (provider) | node | compatible=qcom,kalama-cnoc_cfg; status=(absent); reg raw=0x1600000 0x6200 |
| `/soc/apps-smmu@15000000` (provider) | node | compatible=qcom,qsmmu-v500; status=(absent); reg raw=0x15000000 0x100000 0x151fe000 0x40 |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x41, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x61, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x62, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x63, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x64, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x65, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x66, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x67, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x68, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x69, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x6a, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x6b, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x6c, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x6d, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x6e, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x6f, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x70, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x71, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x72, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x73, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x74, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x75, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x76, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xb5, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xb6, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xb7, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xb8, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xb9, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xba, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xbb, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xbc, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xbd, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xbe, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xbf, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xc0, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x13b, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x13c, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x13d, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x13e, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x13f, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x140, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x141, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x142, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x143, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x144, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x145, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x146, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x147, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x148, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x149, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x14a, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x14b, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x14c, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x14d, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x14e, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x14f, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x150, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x151, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x152, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x153, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x154, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x155, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x156, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x157, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x158, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x159, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x18b, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x18c, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x18d, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x18e, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x18f, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x190, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x191, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x192, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x193, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x194, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x195, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x196, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x197, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x198, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x199, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1a2, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1a3, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x19c, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1a5, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2c2, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1a7, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1a8, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x1a9, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2b1, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2b2, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2b3, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2b4, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2b5, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2b6, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2b7, 0x4] |
| `/soc/apps-smmu@15000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0x2b8, 0x4] |
| `/soc/qcom,gdsc@177004` (provider) | node | compatible=qcom,gdsc; status=ok; reg raw=0x177004 0x4 |
| `/soc/qcom,gdsc@177004` | `proxy-supply` | `/soc/qcom,gdsc@177004` args=[] |
| `/soc/qcom,gdsc@177004` | `clocks` | `/soc/clock-controller@100000` args=[0x0] |
| `/soc/qcom,gdsc@177004` | `parent-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-cxlvl/regulator-pm-v6e-s6-level` args=[] |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob17/regulator-pm-humu-l17` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldog1/regulator-pm-v6g-l1` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldog3/regulator-pm-v6g-l3` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-smpg4/regulator-pm-v6g-s4` (provider) | node | compatible=(none); status=(absent) |
| `/soc/pinctrl@f000000` (provider) | node | compatible=qcom,kalama-pinctrl-v2; status=(absent); reg raw=0xf000000 0x1000000 |
| `/soc/pinctrl@f000000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xd0, 0x4] |
| `/soc/qcom,ipcc@408000` (provider) | node | compatible=qcom,ipcc; status=(absent); reg raw=0x408000 0x1000 |
| `/soc/qcom,ipcc@408000` | `interrupts` | `/soc/interrupt-controller@17100000` args=[0x0, 0xe5, 0x4] |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-lcxlvl/regulator-pm-v6d-s4-level` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-lmxlvl/regulator-pm-v6d-l2-level` (provider) | node | compatible=(none); status=(absent) |
| `/soc/interconnect@1700000` (provider) | node | compatible=qcom,kalama-aggre2_noc; status=(absent); reg raw=0x1700000 0x1e400 |
| `/soc/interconnect@1700000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0xc] |
| `/soc/interrupt-controller@b220000` (provider) | node | compatible=qcom,kalama-pdc, qcom,pdc; status=(absent); reg raw=0xb220000 0x30000 0x174000f0 0x64 |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-nsplvl/regulator-pm-v8-s1-level` (provider) | node | compatible=(none); status=(absent) |
| `/soc/interconnect@320c0000` (provider) | node | compatible=qcom,kalama-nsp_noc; status=(absent); reg raw=0x320c0000 0xe080 |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob15/regulator-pm-humu-l15` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob5/regulator-pm-humu-l5` (provider) | node | compatible=(none); status=(absent) |
| `/soc/power-controller@c300000` (provider) | node | compatible=qcom,kalama-aoss-qmp; status=(absent); reg raw=0xc300000 0x400 |
| `/soc/power-controller@c300000` | `interrupts` | `/soc/qcom,ipcc@408000` args=[0x0, 0x0, 0x1] |
| `/soc/qcom,gdsc@3d99108` (provider) | node | compatible=qcom,gdsc; status=ok; reg raw=0x3d99108 0x4 |
| `/soc/qcom,gdsc@3d99108` | `parent-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-cxlvl/regulator-pm-v6e-s6-level` args=[] |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob14/regulator-pm-humu-l14` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob12/regulator-pm-humu-l12` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldom6/regulator-pm8010m-l6` (provider) | node | compatible=(none); status=(absent) |
| `/soc/qcom,gdsc@139004` (provider) | node | compatible=qcom,gdsc; status=ok; reg raw=0x139004 0x4 |
| `/soc/qcom,gdsc@139004` | `proxy-supply` | `/soc/qcom,gdsc@139004` args=[] |
| `/soc/qcom,gdsc@139004` | `clocks` | `/soc/clock-controller@100000` args=[0x0] |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldof3/regulator-pm-v8-l3` (provider) | node | compatible=(none); status=(absent) |
| `/soc/qcom,gdsc@150018` (provider) | node | compatible=qcom,gdsc; status=ok; reg raw=0x150018 0x4 |
| `/soc/qcom,gdsc@150018` | `clocks` | `/soc/clock-controller@100000` args=[0x0] |
| `/soc/qcom,gdsc@150018` | `parent-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxlvl/regulator-pm-v6e-s3-level` args=[] |
| `/idle-states/silver-c4` (provider) | node | compatible=arm,idle-state; status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-bobb1/regulator-pm-humu-bob1` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob9/regulator-pm-humu-l9` (provider) | node | compatible=(none); status=(absent) |
| `/soc/interconnect@1780000` (provider) | node | compatible=qcom,kalama-mmss_noc; status=(absent); reg raw=0x1780000 0x5b800 |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mmcxlvl/regulator-pm-v6e-s1-level` (provider) | node | compatible=(none); status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mmcxlvl/regulator-pm-v6e-s1-level` | `pm_v6e_s1_level-parent-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-cxlvl/regulator-pm-v6e-s6-mmcx-sup-level` args=[] |
| `/soc/clock-controller@af00000` (provider) | node | compatible=qcom,kalama-dispcc, syscon; status=(absent); reg raw=0xaf00000 0x20000 |
| `/soc/clock-controller@af00000` | `vdd_mm-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mmcxlvl/regulator-pm-v6e-s1-level` args=[] |
| `/soc/clock-controller@af00000` | `vdd_mxa-supply` | `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-mxlvl/regulator-pm-v6e-s3-level` args=[] |
| `/soc/clock-controller@af00000` | `clocks` | `/soc/apps_rsc@17a00000/drv@2/clock-controller` args=[0x0] |
| `/soc/clock-controller@af00000` | `clocks` | `/soc/clocks/sleep_clk` args=[] |
| `/soc/clock-controller@af00000` | `clocks` | `/soc/clock-controller@100000` args=[0xf] |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-ldob13/regulator-pm-humu-l13` (provider) | node | compatible=(none); status=(absent) |
| `/soc/psci/cluster-pd` (provider) | node | compatible=(none); status=(absent) |
| `/soc/pcie_0_pipe_clk` (provider) | node | compatible=fixed-clock; status=(absent) |
| `/soc/pcie_1_phy_aux_clk` (provider) | node | compatible=fixed-clock; status=(absent) |
| `/soc/pcie_1_pipe_clk` (provider) | node | compatible=fixed-clock; status=(absent) |
| `/soc/clocks/sleep_clk` (provider) | node | compatible=fixed-clock; status=(absent) |
| `/soc/apps_rsc@17a00000/drv@2/rpmh-regulator-cxlvl/regulator-pm-v6e-s6-mmcx-sup-level` (provider) | node | compatible=(none); status=(absent) |

## Limits and recovery gaps

- This table does not decode vendor-specific references, `interrupt-map`, clock ID names, pinctrl, assigned-clock variants or resource sequencing. Consult the exact kernel binding and provider driver before interpreting raw cells.
- A missing provider or `#*-cells` requires the corresponding full live FDT and matching kernel binding/driver sources; a runtime-only overlay may require a separately captured live `/sys/firmware/devicetree/base` tree.
- Recovery can supplement actual driver binding, clock/regulator/debugfs and interrupt counters where exported; those are runtime observations, not substitutes for FDT wiring. No device access was performed to produce this table.

## Recovery passive supplement (2026-11-26; self-checked)

The static FDT table above is generated offline. A separate, subsequently authorized passive capture used `scripts/nuwa-recovery-resource-snapshot.js`; the unique adb recovery nuwa gate, qcom identity and existing root were checked. No serial is recorded. No mount, device write, hardware register access, firmware, user or key data was requested.

| Source | Result |
|---|---|
| New symlink snapshot | `panel0-backlight/device` has driver `/sys/bus/platform/drivers/msm_drm` and of_node `/soc/qcom,mdss_mdp@ae00000`; this does not identify the panel. |
| New symlink snapshot | `/sys/bus/platform/devices/a600000.dwc3` binds `dwc3`, of_node `/soc/ssusb@a600000/dwc3@a600000`. USB audio QMI driver and of_node also present. No additional USB PHY binding appeared in the limited platform name match; this is not a full bus enumeration. |
| New mountinfo check | No debugfs mount was present in this process namespace. Existing debugfs clock/regulator summaries unavailable; not mounted or probed. No assumption about rates, regulator voltages or enable state. |
| Reused `recovery/bindings.txt` | UFS `ufshcd-qcom`, UFS PHY `ufs_qcom_phy_qmp_v4_kalama`, DSI `drm_dsi_ctrl`/`dsi_phy`, display `msm-dsi-display`, USB wrapper `msm-dwc3`, ADSP/CDSP `qcom_q6v5_pas`; GPU core driver link unresolved. |
| Reused `recovery/display-input.txt` and previous observation | input7 `fts` binds SPI `fts`; its of_node was separately observed as `/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0`. input2 `uinput-goodix` has no observed driver/of_node. |
| Reused `recovery/interrupts.txt` | Historical Linux IRQ 32 `ufshcd`, 242 `msm_drm`, 294 `dwc3`, 322 `xiaomi_tpfts`; `q6v5` watchdog and IPC rows also present. These are historical counters, not freshly sampled and not proof of DT-to-IRQ translation. No KGSL-named row found. |

Raw local index `out/20261126-recovery-readonly/recovery/resource-supplement-SHA256SUMS` covers the new snapshot and the reused binding/IRQ/input sources; local `out/` remains untracked. The earlier observation contains input7 of_node, not the new snapshot. Previously captured bindings, IRQs, FDT and input data were not reread from the device. Actual panel identity, GPU binding, USB PHY binding beyond prior repeater, and clock/regulator summaries remain unavailable or unconfirmed. These recovery results do not establish XNU runtime behavior.
