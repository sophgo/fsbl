#include <stddef.h>
#include <utils_def.h>
#include <mmio.h>
#include <reg_soc.h>
#include <ddr_sys.h>
#include <ddr_pkg_info.h>
#include "regconfig.h"

//regpatch_ddr3_x16_bga.c for 2133

static struct regpatch _ddr_patch_regs_sip[] = {
	// // tune damp //////
	// {0x08000150, 0xFFFFFFFF, 0x00000005},

	// // CSB & CA driving
	// {0x0800097c, 0xFFFFFFFF, 0x08080404},

	// // CLK driving
	// {0x08000980, 0xFFFFFFFF, 0x08080808},

	// // DQ driving // BYTE0
	// {0x08000a38, 0xFFFFFFFF, 0x00000606},
	// // DQS driving // BYTE0
	// {0x08000a3c, 0xFFFFFFFF, 0x06060606},
	// // DQ driving // BYTE1
	// {0x08000a78, 0xFFFFFFFF, 0x00000606},
	// // DQS driving // BYTE1
	// {0x08000a7c, 0xFFFFFFFF, 0x06060606},

	// //trigger level //////
	// // BYTE0
	// {0x08000b24, 0xFFFFFFFF, 0x00100010},
	// // BYTE1
	// {0x08000b54, 0xFFFFFFFF, 0x00100010},

	// //APHY TX VREFDQ rangex2 [1]
	// //VREF DQ   //
	// {0x08000410, 0xFFFFFFFF, 0x00120002},
	// //APHY TX VREFCA rangex2 [1]
	// //VREF CA  //
	// {0x08000414, 0xFFFFFFFF, 0x00100002},

	// // tx dline code
	// //  BYTE0 DQ
	// {0x08000a00, 0xFFFFFFFF, 0x06430643},
	// {0x08000a04, 0xFFFFFFFF, 0x06430643},
	// {0x08000a08, 0xFFFFFFFF, 0x06430643},
	// {0x08000a0c, 0xFFFFFFFF, 0x06430643},
	// {0x08000a10, 0xFFFFFFFF, 0x00000643},
	// {0x08000a14, 0xFFFFFFFF, 0x0a7e007e},
	// //  BYTE1 DQ
	// {0x08000a40, 0xFFFFFFFF, 0x06480648},
	// {0x08000a44, 0xFFFFFFFF, 0x06480648},
	// {0x08000a48, 0xFFFFFFFF, 0x06480648},
	// {0x08000a4c, 0xFFFFFFFF, 0x06480648},
	// {0x08000a50, 0xFFFFFFFF, 0x00000648},
	// {0x08000a54, 0xFFFFFFFF, 0x0a7e007e},

	// //APHY RX TRIG rangex2[18] & disable lsmode[0]
	// //f0_param_phya_reg_rx_byte0_en_lsmode[0]
	// //f0_param_phya_reg_byte0_en_rec_vol_mode[12]
	// //f0_param_phya_reg_rx_byte0_force_en_lvstl_odt[16]
	// //f0_param_phya_reg_rx_byte0_sel_dqs_rec_vref_mode[8]
	// //param_phya_reg_rx_byte0_en_trig_lvl_rangex2[18]
	// // BYTE0 [0]
	// {0x08000500, 0xFFFFFFFF, 0x00041001},
	// //f0_param_phya_reg_rx_byte1_en_lsmode[0]
	// //f0_param_phya_reg_byte1_en_rec_vol_mode[12]
	// //f0_param_phya_reg_rx_byte0_force_en_lvstl_odt[16]
	// //f0_param_phya_reg_rx_byte0_sel_dqs_rec_vref_mode[8]
	// //param_phya_reg_rx_byte0_en_trig_lvl_rangex2[18]
	// // BYTE1 [0]
	// {0x08000540, 0xFFFFFFFF, 0x00041001},

	// ////////  FOR U02 ///////
	// /////////// U02 enable DQS voltage mode receiver
	// // f0_param_phya_reg_tx_byte0_en_tx_de_dqs[20]
	// {0x08000504, 0xFFFFFFFF, 0x00100000},
	// // f0_param_phya_reg_tx_byte1_en_tx_de_dqs[20]
	// {0x08000544, 0xFFFFFFFF, 0x00100000},
	// /////////// U02 enable MASK voltage mode receiver
	// // param_phya_reg_rx_sel_dqs_wo_pream_mode[2]
	// {0x08000138, 0xFFFFFFFF, 0x00000014},

	// BYTE0 RX DQ deskew
	{0x08000b00, 0xFFFFFFFF, 0x05030705},
	{0x08000b04, 0xFFFFFFFF, 0x03030405},
	// BYTE0  DQ8 deskew [6:0] neg DQS  [15:8]  ;  pos DQS  [23:16]
	{0x08000b08, 0xFFFFFFFF, 0x002c3006},

	// BYTE1 RX DQ deskew
	{0x08000b30, 0xFFFFFFFF, 0x04030204},
	{0x08000b34, 0xFFFFFFFF, 0x03030403},
	// BYTE1  DQ8 deskew [6:0] neg DQS  [15:8]  ;  pos DQS  [23:16]
	{0x08000b38, 0xFFFFFFFF, 0x002a3004},

	// //Read gate TX dline + shift
	// // BYTE0
	{0x08000b0c, 0xFFFFFFFF, 0x00000d60},
	// // BYTE1
	{0x08000b3c, 0xFFFFFFFF, 0x00000d60},

	// CKE dline + shift CKE0 [6:0]+[13:8] ; CKE1 [22:16]+[29:24]
	// {0x08000930, 0xFFFFFFFF, 0x04000400},
	// CSB dline + shift CSB0 [6:0]+[13:8] ; CSB1 [22:16]+[29:24]
	// {0x08000934, 0xFFFFFFFF, 0x04000400},
};

/* External DDR3 (1848K BGA320). The SIP board and the external-DDR3 board
 * share this config; the active table is picked at runtime by
 * ddr_patch_regs_init(). The seed values below are the 1848K training
 * results at 1866 with RX ODT dynamic 120ohm (com-log 2026-11-10 10:29,
 * DDR BIST PASS). No 1848K run exists at 2133 yet, so the same values
 * are used as the starting point and training re-converges from them.
 */
static struct regpatch _ddr_patch_regs_ext[] = {
	// Dynamic RX ODT 120ohm for external DDR3
	{0x0800041c, 0xFFFFFFFF, 0x00000202},

	// BYTE0 TX DQ delay 0..7 and DQ8
	{0x08000a00, 0xFFFFFFFF, 0x0641064b},
	{0x08000a04, 0xFFFFFFFF, 0x0646064b},
	{0x08000a08, 0xFFFFFFFF, 0x0649064c},
	{0x08000a0c, 0xFFFFFFFF, 0x0645064e},
	{0x08000a10, 0xFFFFFFFF, 0x00000646},
	// BYTE0 TX DQS delay
	{0x08000a14, 0xFFFFFFFF, 0x0b060006},

	// BYTE1 TX DQ delay 0..7 and DQ8
	{0x08000a40, 0xFFFFFFFF, 0x06420644},
	{0x08000a44, 0xFFFFFFFF, 0x0644063e},
	{0x08000a48, 0xFFFFFFFF, 0x063f063e},
	{0x08000a4c, 0xFFFFFFFF, 0x0644063a},
	{0x08000a50, 0xFFFFFFFF, 0x00000648},
	// BYTE1 TX DQS delay
	{0x08000a54, 0xFFFFFFFF, 0x0a7e007e},

	// BYTE0 RX DQ deskew
	{0x08000b00, 0xFFFFFFFF, 0x07140012},
	{0x08000b04, 0xFFFFFFFF, 0x07140511},
	// BYTE0  DQ8 deskew [6:0] neg DQS  [15:8]  ;  pos DQS  [23:16]
	{0x08000b08, 0xFFFFFFFF, 0x00384112},

	// BYTE1 RX DQ deskew
	{0x08000b30, 0xFFFFFFFF, 0x1509130d},
	{0x08000b34, 0xFFFFFFFF, 0x0f000d05},
	// BYTE1  DQ8 deskew [6:0] neg DQS  [15:8]  ;  pos DQS  [23:16]
	{0x08000b38, 0xFFFFFFFF, 0x003d420d},

	// //Read gate TX dline + shift
	// // BYTE0
	{0x08000b0c, 0xFFFFFFFF, 0x00000d60},
	// // BYTE1
	{0x08000b3c, 0xFFFFFFFF, 0x00000d60},
};

struct regpatch *ddr_patch_regs;
uint32_t ddr_patch_regs_count;

void ddr_patch_regs_init(void)
{
	if (get_ddr_vendor() == DDR_EXTERN_DDR3) {
		ddr_patch_regs = _ddr_patch_regs_ext;
		ddr_patch_regs_count = ARRAY_SIZE(_ddr_patch_regs_ext);
	} else {
		ddr_patch_regs = _ddr_patch_regs_sip;
		ddr_patch_regs_count = ARRAY_SIZE(_ddr_patch_regs_sip);
	}
}
