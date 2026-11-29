/*
 * MediaTek MT6877 (Dimensity 1080 / ruby) CPU DVFS / Frequency Boost driver.
 *
 * Reads current cluster frequencies (ARMPLL_LL 6x Cortex-A55, ARMPLL_L 2x Cortex-A78,
 * CCIPLL interconnect) and PMIC voltages (MT6359P VSRAM_PROC1/2 via PWRAP 0x10026000,
 * MT6315@6 VBUCK1/VBUCK3 via PMIF-SPMI 0x10027000), and when boot-arg cpu_boost=1 is set,
 * safely raises voltages first (VSRAM then VPROC, verified via DA_VOSEL) and switches
 * cluster PLLs to verified MT6877 OPP targets (defaults: LL=2000 MHz, BL=2400 MHz, CCI=1440 MHz).
 *
 * Boot args:
 *   cpu_boost=1           enable boost (default 0; off/safe on QEMU)
 *   cpu_ll_mhz=<MHz>      Little cluster target (default 2000, cap 2000)
 *   cpu_bl_mhz=<MHz>      Big cluster target    (default 2400, cap 2600)
 *   cpu_cci_mhz=<MHz>     CCI bus target        (default 1440, cap 1560)
 *
 * Telemetry: sysctl kern.hakios.cpufreq
 */

#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/types.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void delay(int usec);

SYSCTL_DECL(_kern_hakios);

/* Physical MMIO bases (verified against live ruby_live.dts & MT6877 Linux kernel) */
#define MT6877_APMIXED_PA       0x1000C000UL  /* ARMPLL_LL/L, CCIPLL */
#define MT6877_MCUCFG_PA        0x0C53A000UL  /* CKDIV1_LL/L/CCI (+0x2A0..0x2E0) */
#define MT6877_PWRAP_PA         0x10026000UL  /* PMIF_SPI -> MT6359P */
#define MT6877_SPMI_PMIF_PA     0x10027000UL  /* PMIF_SPMI -> MT6315@6 */

/* APMIXED PLL CON1 offsets */
#define ARMPLL_LL_CON1          0x020Cu
#define ARMPLL_L_CON1           0x021Cu
#define CCIPLL_CON1             0x023Cu
#define PLL_CON1_DDS_MASK       0x003FFFFFu
#define PLL_CON1_POSDIV_SHIFT   24u
#define PLL_CON1_POSDIV_MASK    0x7u
#define PLL_CON1_CHG            (1u << 31)

/* MCUCFG (+0xA000 base) CKDIV1 offsets */
#define CKDIV1_LL_CFG           0x02A0u
#define CKDIV1_L_CFG            0x02A4u
#define CKDIV1_CCI_CFG          0x02E0u
#define CKDIV1_DIV_SHIFT        17u
#define CKDIV1_DIV_MASK         0x1Fu
#define CKDIV1_MUX_SHIFT        9u
#define CKDIV1_MUX_MASK         0x3u

/* PMIF SWINF_2 offsets (both PWRAP 0x10026000 and SPMI 0x10027000 use SWINF_0=0x0800, ap_swinf_no=2) */
#define PMIF_SWINF2_ACC         0x0880u
#define PMIF_SWINF2_WDATA       0x0884u
#define PMIF_SWINF2_RDATA       0x0894u
#define PMIF_SWINF2_VLD_CLR     0x08A4u
#define PMIF_SWINF2_STA         0x08A8u
#define PMIF_SWINF_FSM_SHIFT    1u
#define PMIF_SWINF_FSM_MASK     0x7u
#define PMIF_FSM_IDLE           0u
#define PMIF_FSM_WFVLDCLR       6u

/* MT6359P (via PWRAP) registers — verified against include/linux/mfd/mt6359p/registers.h */
#define MT6359_HWCID            0x0008u
#define MT6359_VSRAM_PROC1_ELR  0x1B44u  /* MT6359_LDO_VSRAM_PROC1_ELR [6:0] Big SRAM target */
#define MT6359_VSRAM_PROC2_ELR  0x1B46u  /* MT6359_LDO_VSRAM_PROC2_ELR [6:0] Little+CCI SRAM target */
#define MT6359_VSRAM_PROC1_DA   0x1E90u  /* MT6359_LDO_VSRAM_PROC1_VOSEL1 [14:8] DA_VSRAM_PROC1_VOSEL */
#define MT6359_VSRAM_PROC2_DA   0x1EB0u  /* MT6359_LDO_VSRAM_PROC2_VOSEL1 [14:8] DA_VSRAM_PROC2_VOSEL */
#define MT6359_VSRAM_BASE_UV    500000u
#define MT6359_VSRAM_STEP_UV    6250u

/* MT6315@6 (via PMIF-SPMI, slvid=6, EXT_REG_LONG opc=3) registers */
#define MT6315_SLVID            6u
#define MT6315_SWCID_L          0x000Au
#define MT6315_SWCID_H          0x000Bu
#define MT6315_VBUCK1_ELR0      0x1449u  /* VPROC1 (Big 2x A78) target [7:0] */
#define MT6315_VBUCK3_ELR4      0x144Du  /* VPROC2 (Little 6x A55 + CCI) target [7:0] */
#define MT6315_VBUCK1_DBG0      0x1499u  /* DA_VBUCK1_VOSEL [7:0] */
#define MT6315_VBUCK3_DBG0      0x1599u  /* DA_VBUCK3_VOSEL [7:0] */
#define MT6315_BUCK_STEP_UV     6250u    /* uV = sel * 6250 (0x30=300mV .. 0xBF=1193.75mV) */
#define MT6315_SEL_MIN          0x30u
#define MT6315_SEL_MAX          0xBFu

struct mtk_cpufreq_state {
	uint32_t enabled;
	const char *status;
	uint16_t mt6359_hwcid;
	uint16_t mt6315_swcid;

	/* Frequencies in MHz */
	uint32_t ll_before, bl_before, cci_before;
	uint32_t ll_after,  bl_after,  cci_after;
	uint32_t ll_target, bl_target, cci_target;

	/* Raw PLL CON1 / CKDIV1 */
	uint32_t ll_con1_b,  bl_con1_b,  cci_con1_b;
	uint32_t ll_con1_a,  bl_con1_a,  cci_con1_a;
	uint32_t ll_div_b,   bl_div_b,   cci_div_b;
	uint32_t ll_div_a,   bl_div_a,   cci_div_a;

	/* Voltages in uV */
	uint32_t vproc1_b, vproc1_a;   /* Big (6_vbuck1) */
	uint32_t vproc2_b, vproc2_a;   /* Little+CCI (6_vbuck3) */
	uint32_t vsram1_b, vsram1_a;   /* Big SRAM */
	uint32_t vsram2_b, vsram2_a;   /* Little+CCI SRAM */
};

static struct mtk_cpufreq_state g_cpu = { .status = "disabled" };

static inline uint32_t
mmio_r32(vm_offset_t base, uint32_t off)
{
	uint32_t v = *(volatile uint32_t *)(base + off);
	__asm__ volatile("dsb sy" ::: "memory");
	return v;
}

static inline void
mmio_w32(vm_offset_t base, uint32_t off, uint32_t val)
{
	__asm__ volatile("dsb sy" ::: "memory");
	*(volatile uint32_t *)(base + off) = val;
	__asm__ volatile("dsb sy" ::: "memory");
}

/* ---- PWRAP (MT6359P, 16-bit) ---- */
static bool
pwrap_wait_fsm(vm_offset_t base, uint32_t want)
{
	for (uint32_t i = 0; i < 10000u; i++) {
		uint32_t sta = mmio_r32(base, PMIF_SWINF2_STA);
		if (((sta >> PMIF_SWINF_FSM_SHIFT) & PMIF_SWINF_FSM_MASK) == want) {
			return true;
		}
		delay(1);
	}
	return false;
}

static bool
pwrap_read16(vm_offset_t base, uint16_t addr, uint16_t *out)
{
	if (!pwrap_wait_fsm(base, PMIF_FSM_IDLE)) {
		return false;
	}
	/* Read command: write=0, bytecnt=1 (2 bytes -> (1<<16)), addr[15:0] */
	mmio_w32(base, PMIF_SWINF2_ACC, (1u << 16) | (uint32_t)addr);
	if (!pwrap_wait_fsm(base, PMIF_FSM_WFVLDCLR)) {
		return false;
	}
	uint32_t val = mmio_r32(base, PMIF_SWINF2_RDATA);
	mmio_w32(base, PMIF_SWINF2_VLD_CLR, 1u);
	*out = (uint16_t)(val & 0xFFFFu);
	return true;
}

static bool
pwrap_write16(vm_offset_t base, uint16_t addr, uint16_t val)
{
	if (!pwrap_wait_fsm(base, PMIF_FSM_IDLE)) {
		return false;
	}
	mmio_w32(base, PMIF_SWINF2_WDATA, (uint32_t)val);
	/* Write command: write=1 (1<<29), bytecnt=1 (2 bytes -> (1<<16)), addr[15:0] */
	mmio_w32(base, PMIF_SWINF2_ACC, (1u << 29) | (1u << 16) | (uint32_t)addr);
	return pwrap_wait_fsm(base, PMIF_FSM_IDLE);
}

static bool
pwrap_update16(vm_offset_t base, uint16_t addr, uint16_t mask, uint16_t val)
{
	uint16_t cur = 0;
	if (!pwrap_read16(base, addr, &cur)) {
		return false;
	}
	uint16_t nxt = (uint16_t)((cur & ~mask) | (val & mask));
	return pwrap_write16(base, addr, nxt);
}

/* ---- PMIF-SPMI (MT6315@6, 8-bit, EXT_REG_LONG opc=3) ---- */
static bool
spmi_read8(vm_offset_t base, uint8_t slvid, uint16_t addr, uint8_t *out)
{
	if (!pwrap_wait_fsm(base, PMIF_FSM_IDLE)) {
		return false;
	}
	uint32_t cmd = (3u << 30) | (0u << 29) | ((uint32_t)(slvid & 0xFu) << 24) |
	    (0u << 16) | (uint32_t)addr;
	mmio_w32(base, PMIF_SWINF2_ACC, cmd);
	if (!pwrap_wait_fsm(base, PMIF_FSM_WFVLDCLR)) {
		return false;
	}
	uint32_t val = mmio_r32(base, PMIF_SWINF2_RDATA);
	mmio_w32(base, PMIF_SWINF2_VLD_CLR, 1u);
	*out = (uint8_t)(val & 0xFFu);
	return true;
}

static bool
spmi_write8(vm_offset_t base, uint8_t slvid, uint16_t addr, uint8_t val)
{
	if (!pwrap_wait_fsm(base, PMIF_FSM_IDLE)) {
		return false;
	}
	mmio_w32(base, PMIF_SWINF2_WDATA, (uint32_t)val);
	uint32_t cmd = (3u << 30) | (1u << 29) | ((uint32_t)(slvid & 0xFu) << 24) |
	    (0u << 16) | (uint32_t)addr;
	mmio_w32(base, PMIF_SWINF2_ACC, cmd);
	return pwrap_wait_fsm(base, PMIF_FSM_IDLE);
}

/* ---- Frequency decoding & setting ---- */
static uint32_t
decode_ckdiv_factor(uint32_t cfg)
{
	uint32_t d = (cfg >> CKDIV1_DIV_SHIFT) & CKDIV1_DIV_MASK;
	if (d == 8u || d == 0u) {
		return 1u;
	}
	if (d == 10u) {
		return 2u;
	}
	if (d == 11u) {
		return 4u;
	}
	return 1u;
}

static uint32_t
decode_pll_mhz(uint32_t con1, uint32_t ckdiv_cfg)
{
	uint32_t dds = con1 & PLL_CON1_DDS_MASK;
	uint32_t posdiv_bits = (con1 >> PLL_CON1_POSDIV_SHIFT) & PLL_CON1_POSDIV_MASK;
	uint32_t posdiv = 1u << (posdiv_bits <= 4u ? posdiv_bits : 0u);
	uint32_t clkdiv = decode_ckdiv_factor(ckdiv_cfg);
	uint64_t vco_khz = ((uint64_t)dds * 26000ull) >> 14;
	return (uint32_t)(vco_khz / ((uint64_t)posdiv * clkdiv * 1000ull));
}

static void
set_cluster_pll_mhz(vm_offset_t apmixed, uint32_t con1_off,
    vm_offset_t mcucfg, uint32_t ckdiv_off, uint32_t target_mhz)
{
	uint32_t posdiv_bits = 0u;
	uint32_t vco_mhz = target_mhz;

	/* Keep VCO in MT6877 ARMPLL range [1500..3800] MHz */
	while (vco_mhz < 1500u && posdiv_bits < 3u) {
		vco_mhz <<= 1;
		posdiv_bits++;
	}
	uint32_t dds = (uint32_t)((((uint64_t)vco_mhz << 14) + 13ull) / 26ull) & PLL_CON1_DDS_MASK;

	/* Ensure CKDIV1 divider is /1 (value 8) before/with PLL update */
	uint32_t div_cfg = mmio_r32(mcucfg, ckdiv_off);
	uint32_t cur_div = (div_cfg >> CKDIV1_DIV_SHIFT) & CKDIV1_DIV_MASK;
	if (cur_div != 8u) {
		div_cfg = (div_cfg & ~(CKDIV1_DIV_MASK << CKDIV1_DIV_SHIFT)) | (8u << CKDIV1_DIV_SHIFT);
		mmio_w32(mcucfg, ckdiv_off, div_cfg);
		delay(10);
	}

	uint32_t con1 = (posdiv_bits << PLL_CON1_POSDIV_SHIFT) | dds | PLL_CON1_CHG;
	mmio_w32(apmixed, con1_off, con1);
	delay(40);
}

/* Ramp MT6359P VSRAM smoothly upward (never lowers below current) */
static bool
raise_vsram_uv(vm_offset_t pwrap, uint16_t elr_reg, uint16_t da_reg, uint32_t target_uv, uint32_t *out_uv)
{
	uint16_t da_raw = 0;
	if (!pwrap_read16(pwrap, da_reg, &da_raw)) {
		return false;
	}
	uint32_t cur_sel = (da_raw >> 8) & 0x7Fu;
	uint32_t tgt_sel = (target_uv - MT6359_VSRAM_BASE_UV + MT6359_VSRAM_STEP_UV - 1u) / MT6359_VSRAM_STEP_UV;
	if (tgt_sel > 0x68u) { /* cap 1.15V */
		tgt_sel = 0x68u;
	}
	if (cur_sel < tgt_sel) {
		uint32_t sel = cur_sel;
		while (sel < tgt_sel) {
			sel = (sel + 8u < tgt_sel) ? (sel + 8u) : tgt_sel;
			if (!pwrap_update16(pwrap, elr_reg, 0x007Fu, (uint16_t)sel)) {
				return false;
			}
			delay(30);
		}
		delay(80);
	}
	if (!pwrap_read16(pwrap, da_reg, &da_raw)) {
		return false;
	}
	uint32_t fin_sel = (da_raw >> 8) & 0x7Fu;
	*out_uv = MT6359_VSRAM_BASE_UV + fin_sel * MT6359_VSRAM_STEP_UV;
	return fin_sel >= tgt_sel - 1u;
}

/* Ramp MT6315@6 VBUCK smoothly upward (never lowers below current) */
static bool
raise_vproc_uv(vm_offset_t spmi, uint16_t elr_reg, uint16_t dbg_reg, uint32_t target_uv, uint32_t *out_uv)
{
	uint8_t cur_sel = 0;
	if (!spmi_read8(spmi, MT6315_SLVID, dbg_reg, &cur_sel)) {
		return false;
	}
	if (cur_sel < MT6315_SEL_MIN || cur_sel > MT6315_SEL_MAX) {
		return false;
	}
	uint32_t tgt_sel = (target_uv + MT6315_BUCK_STEP_UV - 1u) / MT6315_BUCK_STEP_UV;
	if (tgt_sel > 0xA8u) { /* hard cap 1.050V */
		tgt_sel = 0xA8u;
	}
	if ((uint32_t)cur_sel < tgt_sel) {
		uint32_t sel = cur_sel;
		while (sel < tgt_sel) {
			sel = (sel + 8u < tgt_sel) ? (sel + 8u) : tgt_sel;
			if (!spmi_write8(spmi, MT6315_SLVID, elr_reg, (uint8_t)sel)) {
				return false;
			}
			delay(30);
		}
		delay(80);
	}
	uint8_t fin_sel = 0;
	if (!spmi_read8(spmi, MT6315_SLVID, dbg_reg, &fin_sel)) {
		return false;
	}
	*out_uv = (uint32_t)fin_sel * MT6315_BUCK_STEP_UV;
	return (uint32_t)fin_sel >= tgt_sel - 1u;
}

static int
sysctl_mtk_cpufreq(__unused struct sysctl_oid *oidp, __unused void *arg1,
    __unused int arg2, struct sysctl_req *req)
{
	char buf[512];
	int n = snprintf(buf, sizeof(buf),
	    "status=%s enabled=%u pmic=0x%04x spmi=0x%04x\n"
	    "ll_mhz:  %u -> %u (tgt=%u con1=0x%08x->0x%08x div=0x%08x->0x%08x)\n"
	    "bl_mhz:  %u -> %u (tgt=%u con1=0x%08x->0x%08x div=0x%08x->0x%08x)\n"
	    "cci_mhz: %u -> %u (tgt=%u con1=0x%08x->0x%08x div=0x%08x->0x%08x)\n"
	    "vproc1(BL): %u->%u uV  vsram1(BL): %u->%u uV\n"
	    "vproc2(LL): %u->%u uV  vsram2(LL): %u->%u uV",
	    g_cpu.status, g_cpu.enabled, g_cpu.mt6359_hwcid, g_cpu.mt6315_swcid,
	    g_cpu.ll_before, g_cpu.ll_after, g_cpu.ll_target,
	    g_cpu.ll_con1_b, g_cpu.ll_con1_a, g_cpu.ll_div_b, g_cpu.ll_div_a,
	    g_cpu.bl_before, g_cpu.bl_after, g_cpu.bl_target,
	    g_cpu.bl_con1_b, g_cpu.bl_con1_a, g_cpu.bl_div_b, g_cpu.bl_div_a,
	    g_cpu.cci_before, g_cpu.cci_after, g_cpu.cci_target,
	    g_cpu.cci_con1_b, g_cpu.cci_con1_a, g_cpu.cci_div_b, g_cpu.cci_div_a,
	    g_cpu.vproc1_b, g_cpu.vproc1_a, g_cpu.vsram1_b, g_cpu.vsram1_a,
	    g_cpu.vproc2_b, g_cpu.vproc2_a, g_cpu.vsram2_b, g_cpu.vsram2_a);
	if (n < 0) {
		n = 0;
	}
	return sysctl_io_string(req, buf, (size_t)n, 0, NULL);
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, cpufreq,
    CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED,
    0, 0, sysctl_mtk_cpufreq, "A",
    "MT6877 CPU PLL frequencies and PMIC voltages");

void
hakios_mtk_cpufreq_init(void)
{
	uint32_t en = 0;
	if (!PE_parse_boot_argn("cpu_boost", &en, sizeof(en)) || en == 0) {
		return;
	}
	g_cpu.enabled = en;

	uint32_t ll_tgt = 2000u, bl_tgt = 2400u, cci_tgt = 1440u;
	(void)PE_parse_boot_argn("cpu_ll_mhz", &ll_tgt, sizeof(ll_tgt));
	(void)PE_parse_boot_argn("cpu_bl_mhz", &bl_tgt, sizeof(bl_tgt));
	(void)PE_parse_boot_argn("cpu_cci_mhz", &cci_tgt, sizeof(cci_tgt));
	if (ll_tgt < 1000u) ll_tgt = 1000u;
	if (ll_tgt > 2000u) ll_tgt = 2000u;
	if (bl_tgt < 1200u) bl_tgt = 1200u;
	if (bl_tgt > 2600u) bl_tgt = 2600u;
	if (cci_tgt < 800u) cci_tgt = 800u;
	if (cci_tgt > 1560u) cci_tgt = 1560u;
	g_cpu.ll_target  = ll_tgt;
	g_cpu.bl_target  = bl_tgt;
	g_cpu.cci_target = cci_tgt;

	vm_offset_t apmixed = ml_io_map(MT6877_APMIXED_PA, 0x1000);
	vm_offset_t mcucfg  = ml_io_map(MT6877_MCUCFG_PA,  0x1000);
	vm_offset_t pwrap   = ml_io_map(MT6877_PWRAP_PA,   0x1000);
	vm_offset_t spmi    = ml_io_map(MT6877_SPMI_PMIF_PA, 0x1000);
	if (!apmixed || !mcucfg || !pwrap || !spmi) {
		g_cpu.status = "iomap_fail";
		return;
	}

	/* 1. Snapshot starting frequencies */
	g_cpu.ll_con1_b  = mmio_r32(apmixed, ARMPLL_LL_CON1);
	g_cpu.bl_con1_b  = mmio_r32(apmixed, ARMPLL_L_CON1);
	g_cpu.cci_con1_b = mmio_r32(apmixed, CCIPLL_CON1);
	g_cpu.ll_div_b   = mmio_r32(mcucfg,  CKDIV1_LL_CFG);
	g_cpu.bl_div_b   = mmio_r32(mcucfg,  CKDIV1_L_CFG);
	g_cpu.cci_div_b  = mmio_r32(mcucfg,  CKDIV1_CCI_CFG);
	g_cpu.ll_before  = decode_pll_mhz(g_cpu.ll_con1_b,  g_cpu.ll_div_b);
	g_cpu.bl_before  = decode_pll_mhz(g_cpu.bl_con1_b,  g_cpu.bl_div_b);
	g_cpu.cci_before = decode_pll_mhz(g_cpu.cci_con1_b, g_cpu.cci_div_b);

	g_cpu.ll_con1_a = g_cpu.ll_con1_b;
	g_cpu.bl_con1_a = g_cpu.bl_con1_b;
	g_cpu.cci_con1_a = g_cpu.cci_con1_b;
	g_cpu.ll_div_a = g_cpu.ll_div_b;
	g_cpu.bl_div_a = g_cpu.bl_div_b;
	g_cpu.cci_div_a = g_cpu.cci_div_b;
	g_cpu.ll_after = g_cpu.ll_before;
	g_cpu.bl_after = g_cpu.bl_before;
	g_cpu.cci_after = g_cpu.cci_before;

	/* 2. Verify MT6359P via PWRAP */
	uint16_t hwcid = 0, vs1 = 0, vs2 = 0;
	if (!pwrap_read16(pwrap, MT6359_HWCID, &hwcid) || hwcid != 0x5930u) {
		g_cpu.mt6359_hwcid = hwcid;
		g_cpu.status = "pmic_mismatch";
		printf("mtk_cpufreq: MT6359P hwcid=0x%04x != 0x5930 (LL=%u BL=%u CCI=%u MHz)\n",
		    hwcid, g_cpu.ll_before, g_cpu.bl_before, g_cpu.cci_before);
		return;
	}
	g_cpu.mt6359_hwcid = hwcid;
	if (pwrap_read16(pwrap, MT6359_VSRAM_PROC1_DA, &vs1)) {
		g_cpu.vsram1_b = MT6359_VSRAM_BASE_UV + ((vs1 >> 8) & 0x7Fu) * MT6359_VSRAM_STEP_UV;
		g_cpu.vsram1_a = g_cpu.vsram1_b;
	}
	if (pwrap_read16(pwrap, MT6359_VSRAM_PROC2_DA, &vs2)) {
		g_cpu.vsram2_b = MT6359_VSRAM_BASE_UV + ((vs2 >> 8) & 0x7Fu) * MT6359_VSRAM_STEP_UV;
		g_cpu.vsram2_a = g_cpu.vsram2_b;
	}

	/* 3. Verify MT6315@6 via PMIF-SPMI */
	uint8_t id_l = 0, id_h = 0, vp1 = 0, vp2 = 0;
	(void)spmi_read8(spmi, MT6315_SLVID, MT6315_SWCID_L, &id_l);
	(void)spmi_read8(spmi, MT6315_SLVID, MT6315_SWCID_H, &id_h);
	g_cpu.mt6315_swcid = ((uint16_t)id_h << 8) | id_l;

	bool spmi_ok = spmi_read8(spmi, MT6315_SLVID, MT6315_VBUCK1_DBG0, &vp1) &&
	    spmi_read8(spmi, MT6315_SLVID, MT6315_VBUCK3_DBG0, &vp2) &&
	    vp1 >= MT6315_SEL_MIN && vp1 <= MT6315_SEL_MAX &&
	    vp2 >= MT6315_SEL_MIN && vp2 <= MT6315_SEL_MAX;
	if (spmi_ok) {
		g_cpu.vproc1_b = (uint32_t)vp1 * MT6315_BUCK_STEP_UV;
		g_cpu.vproc2_b = (uint32_t)vp2 * MT6315_BUCK_STEP_UV;
		g_cpu.vproc1_a = g_cpu.vproc1_b;
		g_cpu.vproc2_a = g_cpu.vproc2_b;
	}

	if (en == 2u) {
		/* cpu_boost=2: read-only probe mode */
		g_cpu.status = spmi_ok ? "probe_ok" : "probe_no_spmi";
		printf("mtk_cpufreq: probe LL=%u BL=%u CCI=%u MHz, VPROC1=%u VPROC2=%u VSRAM1=%u VSRAM2=%u uV\n",
		    g_cpu.ll_before, g_cpu.bl_before, g_cpu.cci_before,
		    g_cpu.vproc1_b, g_cpu.vproc2_b, g_cpu.vsram1_b, g_cpu.vsram2_b);
		return;
	}

	if (!spmi_ok) {
		g_cpu.status = "spmi_fail_hold";
		printf("mtk_cpufreq: SPMI MT6315@6 read invalid (swcid=0x%04x vp1=0x%02x vp2=0x%02x); holding LK clocks\n",
		    g_cpu.mt6315_swcid, vp1, vp2);
		return;
	}

	/* 4. Raise voltages FIRST (strict MT6877 OPP order: VSRAM -> VPROC) */
	uint32_t bl_vproc_uv = (bl_tgt > 2400u) ? 1050000u : 1000000u;
	uint32_t bl_vsram_uv = 1100000u;
	uint32_t ll_vproc_uv = 1000000u;
	uint32_t ll_vsram_uv = 1100000u;

	/* Interleave VSRAM/VPROC stepping so 100 mV <= (VSRAM - VPROC) <= 250 mV at every step */
	bool bl_volt_ok =
	    raise_vsram_uv(pwrap, MT6359_VSRAM_PROC1_ELR, MT6359_VSRAM_PROC1_DA, 950000u, &g_cpu.vsram1_a) &&
	    raise_vproc_uv(spmi, MT6315_VBUCK1_ELR0, MT6315_VBUCK1_DBG0, 850000u, &g_cpu.vproc1_a) &&
	    raise_vsram_uv(pwrap, MT6359_VSRAM_PROC1_ELR, MT6359_VSRAM_PROC1_DA, bl_vsram_uv, &g_cpu.vsram1_a) &&
	    raise_vproc_uv(spmi, MT6315_VBUCK1_ELR0, MT6315_VBUCK1_DBG0, bl_vproc_uv, &g_cpu.vproc1_a);
	bool ll_volt_ok =
	    raise_vsram_uv(pwrap, MT6359_VSRAM_PROC2_ELR, MT6359_VSRAM_PROC2_DA, ll_vsram_uv, &g_cpu.vsram2_a) &&
	    raise_vproc_uv(spmi, MT6315_VBUCK3_ELR4, MT6315_VBUCK3_DBG0, ll_vproc_uv, &g_cpu.vproc2_a);

	/* 5. Apply cluster PLL targets only for rails whose voltage verified OK */
	if (bl_volt_ok && bl_tgt > g_cpu.bl_before) {
		set_cluster_pll_mhz(apmixed, ARMPLL_L_CON1, mcucfg, CKDIV1_L_CFG, bl_tgt);
	}
	if (ll_volt_ok) {
		if (ll_tgt > g_cpu.ll_before) {
			set_cluster_pll_mhz(apmixed, ARMPLL_LL_CON1, mcucfg, CKDIV1_LL_CFG, ll_tgt);
		}
		if (cci_tgt > g_cpu.cci_before) {
			set_cluster_pll_mhz(apmixed, CCIPLL_CON1, mcucfg, CKDIV1_CCI_CFG, cci_tgt);
		}
	}

	/* 6. Read back final clocks */
	g_cpu.ll_con1_a  = mmio_r32(apmixed, ARMPLL_LL_CON1);
	g_cpu.bl_con1_a  = mmio_r32(apmixed, ARMPLL_L_CON1);
	g_cpu.cci_con1_a = mmio_r32(apmixed, CCIPLL_CON1);
	g_cpu.ll_div_a   = mmio_r32(mcucfg,  CKDIV1_LL_CFG);
	g_cpu.bl_div_a   = mmio_r32(mcucfg,  CKDIV1_L_CFG);
	g_cpu.cci_div_a  = mmio_r32(mcucfg,  CKDIV1_CCI_CFG);
	g_cpu.ll_after   = decode_pll_mhz(g_cpu.ll_con1_a,  g_cpu.ll_div_a);
	g_cpu.bl_after   = decode_pll_mhz(g_cpu.bl_con1_a,  g_cpu.bl_div_a);
	g_cpu.cci_after  = decode_pll_mhz(g_cpu.cci_con1_a, g_cpu.cci_div_a);

	g_cpu.status = (bl_volt_ok && ll_volt_ok) ? "boosted" : "partial_volt_fail";
	printf("mtk_cpufreq: %s LL %u->%u MHz, BL %u->%u MHz, CCI %u->%u MHz (VPROC1=%u VPROC2=%u VSRAM1=%u VSRAM2=%u uV)\n",
	    g_cpu.status,
	    g_cpu.ll_before, g_cpu.ll_after,
	    g_cpu.bl_before, g_cpu.bl_after,
	    g_cpu.cci_before, g_cpu.cci_after,
	    g_cpu.vproc1_a, g_cpu.vproc2_a, g_cpu.vsram1_a, g_cpu.vsram2_a);
}
