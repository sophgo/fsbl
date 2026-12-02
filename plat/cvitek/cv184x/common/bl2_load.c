#include <debug.h>
#include <console.h>
#include <platform.h>
#include <rom_api.h>
#include <bl2.h>
#include <cli.h>
#include <string.h>
#include <decompress.h>
#include <delay_timer.h>
#include <security/security.h>
#include <tempsen.h>
#include <spinor/cv_dw_spinor.h>
#include <spinand/cvi_spinand.h>
#include <emmc/emmc.h>
#include <cvipart.h>
#include <stdbool.h>
#include <crc16.h>
#if defined(CONFIG_BOARD_palladium)
#include <ddr_sys_bring_up_pld.h>
#elif defined(CONFIG_BOARD_fpga)
#else
	#include <ddr.h>
#endif

// 512 up align
#define ALIGN_TO_BLOCK_SIZE(size)  (((size) + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE)

struct rom_api p_rom_api = {
	.get_boot_src = (void *)0x0000000004400020,
	.set_boot_src = (void *)0x0000000004400040,
	.load_image = (void *)0x0000000004400060,
	.flash_init = (void *)0x0000000004400080,
	.image_crc = (void *)0x00000000044000a0,
	.get_number_of_retries = (void *)0x00000000044000c0,
	.verify_rsa = (void *)0x00000000044000e0,
	.cryptodma_aes_decrypt = (void *)0x0000000004400100
};

//#define BL2_USE_CLI
//#define BL2_ACCESS_BT256MB //bl2 cpu access bigthan 256M byte addrspace
struct _time_records *time_records = (void *)TIME_RECORDS_ADDR;
struct fip_param1 *fip_param1 = (void *)PARAM1_BASE;
static struct fip_param2 fip_param2 __aligned(BLOCK_SIZE);

static union {
	#if !defined(CONFIG_BOARD_palladium) && !defined(CONFIG_BOARD_fpga)
	struct ddr_param ddr_param;
	#endif
	struct blcp_2nd_header blcp_2nd_header;
	struct loader_2nd_header loader_2nd_header;
	uint8_t buf[BLOCK_SIZE];
} sram_union_buf __aligned(BLOCK_SIZE);

#define BL2_LOAD_IMAGE_SPLIT	0

void print_sram_log(void)
{
	uint32_t *const log_size = (void *)BOOT_LOG_LEN_ADDR;
	uint8_t *const log_buf = (void *)phys_to_dma(BOOT_LOG_BUF_BASE);
	uint32_t i;

	const char m1[] = "\nSRAM Log: ========================================\n";
	const char m2[] = "\nSRAM Log end: ====================================\n";

	for (i = 0; m1[i]; i++)
		console_putc(m1[i]);

	for (i = 0; i < *log_size; i++)
		console_putc(log_buf[i]);

	for (i = 0; m2[i]; i++)
		console_putc(m2[i]);
}

void rom_api_redirect(void)
{
	if (!(mmio_read_32(REG_TOP_CONF_INFO) & 0x00100000))
		return;
	NOTICE("%s, %d. Redirect the rom api address.\n", __FUNCTION__, __LINE__);
	p_rom_api.get_boot_src = (void *)0x0000000005400020;
	p_rom_api.set_boot_src = (void *)0x0000000005400040;
	p_rom_api.load_image = (void *)0x0000000005400060;
	p_rom_api.flash_init = (void *)0x0000000005400080;
	p_rom_api.image_crc = (void *)0x00000000054000a0;
	p_rom_api.get_number_of_retries = (void *)0x00000000054000c0;
	p_rom_api.verify_rsa = (void *)0x00000000054000e0;
	p_rom_api.cryptodma_aes_decrypt = (void *)0x0000000005400100;
}

#if BL2_LOAD_IMAGE_SPLIT
#define ALIGNMENT_THRESHOLD (512 * 1024) // 512KB threshold for alignment
int bl2_load_image_split(void *buf, uint32_t offset, size_t image_size, int retry_num)
{
	unsigned int ret;
	unsigned char *split_start, *split_end;
	unsigned char *start_addr = buf;
	unsigned char *end_addr = buf + image_size;
	unsigned char *aligned_start = (unsigned char *)((size_t)start_addr & ~(ALIGNMENT_THRESHOLD - 1));
	unsigned char *aligned_end = (unsigned char *)(((size_t)end_addr + ALIGNMENT_THRESHOLD - 1)
				& ~(ALIGNMENT_THRESHOLD - 1));

	INFO("Aligned memory segments: start: %p, end: %p.\n", aligned_start, aligned_end);
	for (unsigned char *addr = aligned_start; addr < aligned_end; addr += ALIGNMENT_THRESHOLD) {
		if (addr < start_addr)
			split_start = start_addr;
		else
			split_start = addr;

		if ((addr + ALIGNMENT_THRESHOLD) > end_addr)
			split_end = end_addr;
		else
			split_end = addr + ALIGNMENT_THRESHOLD;

		INFO("Start: %p, End: %p\n", split_start, split_end);
		ret = load_data_from_storage(split_start, offset,
						 split_end - split_start, retry_num, 1);
		if (ret < 0) {
			ERROR("fail to load image split! loadaddr:0x%x, size:%d, retry:%d\n",
				  offset, split_end - split_start, retry_num);
			return ret;
		}
		offset += split_end - split_start;
	}

	return 0;
}
#endif

static int emmc_read_fip_bl2(uint32_t offset, uint32_t size, uintptr_t buf)
{
	int lba = 0;

	if (((offset & EMMC_BLOCK_MASK) != 0) ||
		((buf & EMMC_BLOCK_MASK) != 0) || ((size & EMMC_BLOCK_MASK) != 0))
		return -1;

	lba = offset / EMMC_BLOCK_SIZE;

	INFO("%s offset %x,lba %d, size %d, dst buf 0x%lx\n", __func__, offset,
		 lba, size, buf);

	if (size !=
		emmc_partition_read_blocks(EMMC_PARTITION_BOOT1, lba, buf, size))
		return -1;

	return 0;
}

int load_data_from_storage(void *buffer, uint32_t offset, uint32_t size,
			   int retry, u_int8_t is_read_fip_partition)
{
	int ret = 0;

	if (p_rom_api.get_boot_src() == BOOT_SRC_EMMC) {
		if (is_read_fip_partition) {
			uint32_t retry_offset =
				retry * FIP_RETRY_OFFSET + offset;

			ret = emmc_read_fip_bl2(retry_offset, size,
						(uintptr_t)buffer);
		} else {
			ret = emmc_read_blocks(offset / 512, (uintptr_t)buffer, size);
		}
	} else if (p_rom_api.get_boot_src() == BOOT_SRC_SPI_NOR) {
		ret = cv_dw_spinor_read(buffer, offset, size);
	} else if (p_rom_api.get_boot_src() == BOOT_SRC_SPI_NAND && (!is_read_fip_partition)) {
		static int count;

		if (!count)
			get_nand_info();
		count++;
		ret = cv_spi_nand_read_skip_bad(buffer, offset, size);
	} else {
		ret = p_rom_api.load_image(buffer, offset, size, retry);
	}

	// uint64_t data = *(uint64_t *)(uintptr_t)buffer;
	INFO("storage:(ret:%d)(%p, 0x%x, 0x%x, %d, 0x%lx)\n",
	     ret, buffer, offset, size, retry, *(uint64_t *)(uintptr_t)buffer);
	return ret;
}

int load_param2(int retry)
{
	uint32_t crc;
	int ret = -1;

	INFO("[BL2] Load param2: size=0x%lx buf=%p\n", sizeof(fip_param2), &fip_param2);
#if BL2_LOAD_IMAGE_SPLIT
	ret = bl2_load_image_split(&fip_param2, fip_param1->param2_loadaddr, PARAM2_SIZE, retry);
#else
	ret = p_rom_api.load_image(&fip_param2, fip_param1->param2_loadaddr,
											PARAM2_SIZE, retry);
#endif
	if (ret < 0) {
		ERROR("load param2 failed! loadaddr:0x%x, size:%d, retry:%d\n",
			  fip_param1->param2_loadaddr, PARAM2_SIZE, retry);
		return ret;
	}

	if (fip_param2.magic1 != FIP_PARAM2_MAGIC1) {
		WARN("LP2_NOMAGIC\n");
		return -1;
	}

	crc = crc16_ccitt_with_tag(&fip_param2.reserved1, sizeof(fip_param2) - 12);
	if (crc != fip_param2.param2_cksum) {
		ERROR("param2_cksum (0x%x/0x%x)\n", crc, fip_param2.param2_cksum);
		return -1;
	}

	INFO("[BL2] param2 loaded (crc ok)\n");

	return 0;
}

int load_ddr_param(int retry)
{
	return 0;
}

int load_ddr(void)
{
	int retry = 0;

retry_from_flash:
	for (retry = 0; retry < p_rom_api.get_number_of_retries(); retry++) {
		if (load_param2(retry) < 0)
			continue;

		if (load_ddr_param(retry) < 0)
			continue;

		break;
	}

	if (retry >= p_rom_api.get_number_of_retries()) {
		switch (p_rom_api.get_boot_src()) {
		case BOOT_SRC_UART:
		case BOOT_SRC_SD:
		case BOOT_SRC_USB:
			WARN("DL cancelled. Load flash. (%d).\n", retry);
			// Continue to boot from flash if boot from external source
			p_rom_api.flash_init();
			goto retry_from_flash;
		default:
			ERROR("Failed to load DDR param (%d).\n", retry);
			plat_panic_handler();
		}
	}

	time_records->ddr_init_start = read_time_ms();

#if defined(CONFIG_BOARD_palladium)
	ddr_sys_bring_up();
#elif defined(CONFIG_BOARD_fpga)
#else
	//TODO: tmp modifications for fpga testing
	ddr_init(&sram_union_buf.ddr_param);
#endif

#ifdef  BL2_USE_CLI
	tempsen_init();
	cli_simple_loop(1);
#endif
	time_records->ddr_init_end = read_time_ms();
	return 0;
}


static int check_blcp_2nd_header(struct blcp_2nd_header *header)
{
	if (!header->blcp_2nd_runaddr) {
		NOTICE("No C906L image.\n");
		return 1;
	}

	if (!IN_RANGE(header->blcp_2nd_runaddr, DRAM_BASE, DRAM_SIZE)) {
		ERROR("blcp_2nd_runaddr (0x%lx) is not in DRAM.\n", header->blcp_2nd_runaddr);
		plat_panic_handler();
	}

	if (!IN_RANGE(header->blcp_2nd_runaddr + header->blcp_2nd_size, DRAM_BASE, DRAM_SIZE)) {
		ERROR("blcp_2nd_size (0x%x) is not in DRAM.\n", header->blcp_2nd_size);
		plat_panic_handler();
	}

	switch (header->blcp_2nd_comp_type) {
	case LOADER_2ND_MAGIC_LZMA:
		header->blcp_2nd_comp_type = COMP_LZMA;
		break;
	case LOADER_2ND_MAGIC_LZ4:
		header->blcp_2nd_comp_type = COMP_LZ4;
		break;
	default:
		header->blcp_2nd_comp_type = COMP_NONE;
		break;
	}

	if (header->blcp_2nd_comp_type <= COMP_NONE && header->blcp_2nd_comp_type >= COMP_MAX) {
		if (!IN_RANGE(header->blcp_2nd_comp_addr, DRAM_BASE, DRAM_SIZE)) {
			ERROR("blcp_2nd_comp_addr (0x%lx) is not in DRAM.\n", header->blcp_2nd_comp_addr);
			plat_panic_handler();
		}

		if (!IN_RANGE(header->blcp_2nd_comp_addr + header->blcp_2nd_comp_size, DRAM_BASE, DRAM_SIZE)) {
			ERROR("blcp_2nd_comp_size (0x%x) is not in DRAM.\n", header->blcp_2nd_comp_size);
			plat_panic_handler();
		}
	}
#ifdef SECOND_OFFSET
	if ((p_rom_api.get_boot_src() == BOOT_SRC_SD
		|| p_rom_api.get_boot_src() == BOOT_SRC_USB
		|| p_rom_api.get_boot_src() == BOOT_SRC_UART)
		&& header->blcp_2nd_loadaddr == SECOND_OFFSET)
	{
		NOTICE("Wouldn't boot up RTOS, cause image didn't build in to fip.bin when boot src is SD.\n");
		return 1;
	}
#endif

	return 0;
}

int load_user_param_and_logo(int retry)
{
#if defined(LOGO_OFFSET) && (CVIMMAP_RTOS_LOGO_SIZE > 0)
	int ret = -1;
	void *image_buf = NULL;
	u_int8_t is_read_fip_partition = 1;

	image_buf  = (void *)(uintptr_t)CVIMMAP_RTOS_LOGO_ADDR;

	INFO("[BL2] Load logo: off=0x%x size=%d buf=%p\n", LOGO_OFFSET, LOGO_SIZE, image_buf);
	if (p_rom_api.get_boot_src() == BOOT_SRC_EMMC || p_rom_api.get_boot_src() == BOOT_SRC_SPI_NAND)
		is_read_fip_partition = 0;

	// load blcp 2nd image from flash to run comp address, and speed up freqency
	ret = load_data_from_storage(image_buf, LOGO_OFFSET, LOGO_SIZE, retry,
									is_read_fip_partition);

	if (ret < 0) {
		ERROR("load logo failed! loadaddr:0x%x, size:%d, retry:%d\n",
			  LOGO_OFFSET, LOGO_SIZE, retry);
		return ret;
	}

	INFO("[BL2] logo loaded\n");
#endif
#ifdef PARAM_OFFSET
	if (BL_PARAM_RUNADDR) {
		int ret = -1;
		void *image_buf = NULL;
		u_int8_t is_read_fip_partition = 1;

		image_buf  = (void *)(uintptr_t)BL_PARAM_RUNADDR;

		INFO("[BL2] Load param: off=0x%x size=%d buf=%p\n", PARAM_OFFSET, PARAM_SIZE, image_buf);
		if (p_rom_api.get_boot_src() == BOOT_SRC_EMMC || p_rom_api.get_boot_src() == BOOT_SRC_SPI_NAND)
			is_read_fip_partition = 0;

		// load blcp 2nd image from flash to run comp address, and speed up freqency
		ret = load_data_from_storage(image_buf, PARAM_OFFSET, PARAM_SIZE, retry,
										is_read_fip_partition);

		if (ret < 0) {
			ERROR("load param failed! loadaddr:0x%x, size:%d, retry:%d\n",
				  PARAM_OFFSET, PARAM_SIZE, retry);
			return ret;
		}
		INFO("[BL2] param loaded\n");
	}
#endif
	return 0;
}

int load_blcp_2nd(int retry)
{
	int ret = -1;
	uint32_t crc = 0;
	uint32_t rtos_base = 0;
	void *image_buf = NULL;
#ifdef SECOND_OFFSET
	bool is_build_in_fip = true;
#endif
	uint32_t raw_image_size = 0;
	uint8_t is_read_fip_partition = 1;
	uint32_t header_size = sizeof(struct blcp_2nd_header);
	struct blcp_2nd_header *blcp_2nd_header = &sram_union_buf.blcp_2nd_header;

	// if no blcp_2nd, set release_blcp_2nd previou and change it end of function.
	time_records->release_blcp_2nd = read_time_ms();

#ifdef SECOND_OFFSET
	//fip_param2.blcp_2nd_loadaddr == 0, means didn't build in fip.bin.
	if (!fip_param2.blcp_2nd_loadaddr)
		is_build_in_fip = false;

	if (!is_build_in_fip) {
		if (p_rom_api.get_boot_src() == BOOT_SRC_SD
		    || p_rom_api.get_boot_src() == BOOT_SRC_USB
		    || p_rom_api.get_boot_src() == BOOT_SRC_UART) {
			// During SD/USB/UART download the host only serves fip.bin, so the
			// blcp_2nd partition at SECOND_OFFSET is not reachable. Reading it
			// would request data past the end of fip.bin and hang the download.
			// Skip it here (same as mars37 v6.2.1); it is loaded from flash on a
			// normal boot.
			NOTICE("Wouldn't boot up RTOS, cause image didn't build in to fip.bin when boot src is SD/USB/UART.\n");
			return 0;
		} else {
			if (p_rom_api.get_boot_src() == BOOT_SRC_EMMC
			    || p_rom_api.get_boot_src() == BOOT_SRC_SPI_NAND)
				is_read_fip_partition = 0;

			//get the header from the image
			ret = load_data_from_storage((void *)blcp_2nd_header,
						     SECOND_OFFSET,
						     BLOCK_SIZE, retry, is_read_fip_partition);
			if (ret < 0 || blcp_2nd_header->blcp_2nd_magic != BLCP_2ND_MAGIC) {
				printf("[%s] load blcp 2nd image failed(ret: %d)(magic: 0x%x)\n",
				       __func__, ret, blcp_2nd_header->blcp_2nd_magic);
				return ret;
			}
			blcp_2nd_header->blcp_2nd_loadaddr = SECOND_OFFSET;
		}
	} else
#endif
	{
		header_size = 0;
		memcpy((char *)&blcp_2nd_header->blcp_2nd_cksum, (char *)&fip_param2.blcp_2nd_cksum,
			  (char *)&blcp_2nd_header->blcp_2nd_reserved - (char *)&blcp_2nd_header->blcp_2nd_cksum);
	}

	NOTICE("C2S/0x%x, 0x%lx/0x%x/0x%lx, 0x%x/0x%x/0x%lx.\n",
	       blcp_2nd_header->blcp_2nd_cksum,
	       blcp_2nd_header->blcp_2nd_loadaddr, blcp_2nd_header->blcp_2nd_size,
	       blcp_2nd_header->blcp_2nd_runaddr,
	       blcp_2nd_header->blcp_2nd_comp_type, blcp_2nd_header->blcp_2nd_comp_size,
	       blcp_2nd_header->blcp_2nd_comp_addr);

	if (check_blcp_2nd_header(blcp_2nd_header))
		return 0;

	if (blcp_2nd_header->blcp_2nd_comp_type > COMP_NONE && blcp_2nd_header->blcp_2nd_comp_type < COMP_MAX) {
		image_buf = (void *)(uintptr_t)blcp_2nd_header->blcp_2nd_comp_addr;
		raw_image_size = blcp_2nd_header->blcp_2nd_comp_size;
	} else {
		image_buf = (void *)(uintptr_t)blcp_2nd_header->blcp_2nd_runaddr;
		raw_image_size = blcp_2nd_header->blcp_2nd_size;
	}

	// load blcp 2nd image from flash to run comp address, and speed up freqencyCVIMMAP_FSBL_C906L_START_ADDR
	ret = load_data_from_storage(image_buf - header_size,
				     (blcp_2nd_header->blcp_2nd_loadaddr),
				     ALIGN_TO_BLOCK_SIZE(raw_image_size + header_size), retry, is_read_fip_partition);
	if (ret < 0) {
		ERROR("load blcp 2nd failed! loadaddr:0x%lx, size:%d, retry:%d\n",
		      blcp_2nd_header->blcp_2nd_loadaddr, raw_image_size, retry);
		return ret;
	}

	crc = crc16_ccitt_with_tag(image_buf, raw_image_size);
	if (crc != blcp_2nd_header->blcp_2nd_cksum) {
		ERROR("blcp_2nd_cksum (0x%x/0x%x)\n", crc, blcp_2nd_header->blcp_2nd_cksum);
		for (int i = 0; i <= raw_image_size / sizeof(uint16_t); i++) {
			if (i == 512) {
				i = (raw_image_size - 512) / sizeof(uint16_t);
				printf("\n........................\n");
			}
			if (i % 16 == 0) {
				printf("\n");
				printf("%p(%lx):\n",
				       ((uint16_t *)(uintptr_t)image_buf + i), i * sizeof(uint16_t) + header_size);
			}
			printf("%04x ", *((uint16_t *)(uintptr_t)image_buf + i));
		}
		printf("\n");
		return -1;
	}

	ret = dec_verify_image(image_buf, raw_image_size, 0, fip_param1);
	if (ret < 0) {
		ERROR("verify blcp 2nd (%d)\n", ret);
		return ret;
	}
	time_records->load_loader_2nd_end = read_time_ms();

	// if the blcp 2nd image has been compressed, decompressing it.
	time_records->fsbl_decomp_start = read_time_ms();
	if (blcp_2nd_header->blcp_2nd_comp_type > COMP_NONE &&
		blcp_2nd_header->blcp_2nd_comp_type < COMP_MAX) {
		size_t dst_size = BLCP_2ND_DECOMP_DST_SIZE;

		ret = decompress((void *)(uintptr_t)blcp_2nd_header->blcp_2nd_runaddr,
						&dst_size,
						(void *)(uintptr_t)image_buf,
						blcp_2nd_header->blcp_2nd_comp_size,
						blcp_2nd_header->blcp_2nd_comp_type);
		if (ret < 0) {
			ERROR("Failed to decompress blcp_2nd (%d/%u)\n", ret,
				blcp_2nd_header->blcp_2nd_size);
			return -1;
		}
		blcp_2nd_header->blcp_2nd_size = dst_size;
	} else {
		blcp_2nd_header->blcp_2nd_runaddr = (uint32_t)(uintptr_t)image_buf;
	}
	flush_dcache_range(blcp_2nd_header->blcp_2nd_runaddr, blcp_2nd_header->blcp_2nd_size);

	rtos_base = mmio_read_32(AXI_SRAM_RTOS_BASE);
	init_comm_info();

	switch (p_rom_api.get_boot_src()) {
	case BOOT_SRC_UART:
	// case BOOT_SRC_SD:
	// case BOOT_SRC_USB:
		break;

	default:
		time_records->release_blcp_2nd = read_time_ms();
		if (rtos_base == CVI_RTOS_MAGIC_CODE)
			mmio_write_32(AXI_SRAM_RTOS_BASE, blcp_2nd_header->blcp_2nd_runaddr);
		else
			reset_c906l(blcp_2nd_header->blcp_2nd_runaddr);
	}
	NOTICE("[BL2] Load blcp_2nd(C906L): run=0x%lx size=0x%x\n",
	       blcp_2nd_header->blcp_2nd_runaddr, blcp_2nd_header->blcp_2nd_size);
	return 0;
}

int load_monitor(int retry, uint64_t *monitor_entry)
{
	uint32_t crc;
	int ret = -1;

	INFO("[BL2] monitor(BL31): load=0x%lx run=0x%lx size=0x%x\n", fip_param2.monitor_loadaddr,
	     fip_param2.monitor_runaddr, fip_param2.monitor_size);

	if (!fip_param2.monitor_runaddr) {
		NOTICE("[BL2] No monitor(BL31)\n");
		return 0;
	}

	if (!IN_RANGE(fip_param2.monitor_runaddr, DRAM_BASE, DRAM_SIZE)) {
		ERROR("monitor_runaddr (0x%lx) is not in DRAM.\n", fip_param2.monitor_runaddr);
		plat_panic_handler();
	}

	if (!IN_RANGE(fip_param2.monitor_runaddr + fip_param2.monitor_size, DRAM_BASE, DRAM_SIZE)) {
		ERROR("monitor_size (0x%x) is not in DRAM.\n", fip_param2.monitor_size);
		plat_panic_handler();
	}

// #ifdef USB_DL_BY_FSBL
// 	if (p_rom_api.get_boot_src() == BOOT_SRC_USB)
// 		ret = load_image_by_usb((void *)(uintptr_t)fip_param2.monitor_runaddr, fip_param2.monitor_loadaddr,
// 					fip_param2.monitor_size, retry);
// 	else
// #endif
#if BL2_LOAD_IMAGE_SPLIT
	ret = bl2_load_image_split((void *)(uintptr_t)fip_param2.monitor_runaddr, fip_param2.monitor_loadaddr,
				   fip_param2.monitor_size, retry);
#else
	ret = load_data_from_storage((void *)(uintptr_t)fip_param2.monitor_runaddr,
					 fip_param2.monitor_loadaddr,
					 fip_param2.monitor_size, retry, 1);
#endif
	if (ret < 0) {
		ERROR("load monitor failed! loadaddr:0x%lx, size:%d, retry:%d\n",
			  fip_param2.monitor_loadaddr, fip_param2.monitor_size, retry);
		return ret;
	}

	crc = crc16_ccitt_with_tag((void *)(uintptr_t)fip_param2.monitor_runaddr, fip_param2.monitor_size);
	if (crc != fip_param2.monitor_cksum) {
		ERROR("monitor_cksum (0x%x/0x%x)\n", crc, fip_param2.monitor_cksum);
		return -1;
	}

	ret = dec_verify_image((void *)(uintptr_t)fip_param2.monitor_runaddr, fip_param2.monitor_size, 0, fip_param1);
	if (ret < 0) {
		ERROR("verify monitor (%d)\n", ret);
		return ret;
	}

	flush_dcache_range(fip_param2.monitor_runaddr, fip_param2.monitor_size);
	NOTICE("[BL2] Load monitor(BL31): run=0x%lx size=0x%x\n",
	       fip_param2.monitor_runaddr, fip_param2.monitor_size);

	*monitor_entry = fip_param2.monitor_runaddr;

	return 0;
}

int load_bl32(int retry)
{
	uint32_t crc;
	int ret = -1;
	INFO("[BL2] bl32: load=0x%lx run=0x%lx size=0x%x\n", fip_param2.bl32_loadaddr,
	     fip_param2.bl32_runaddr, fip_param2.bl32_size);

	if (!fip_param2.bl32_runaddr) {
		NOTICE("[BL2] No bl32\n");
		return 0;
	}

	if (!IN_RANGE(fip_param2.bl32_runaddr, DRAM_BASE, DRAM_SIZE)) {
		ERROR("bl32_runaddr (0x%lx) is not in DRAM.\n", fip_param2.bl32_runaddr);
		plat_panic_handler();
	}

	if (!IN_RANGE(fip_param2.bl32_runaddr + fip_param2.bl32_size, DRAM_BASE, DRAM_SIZE)) {
		ERROR("bl32_size (0x%x) is not in DRAM.\n", fip_param2.bl32_size);
		plat_panic_handler();
	}

// #ifdef USB_DL_BY_FSBL
// 	if (p_rom_api.get_boot_src() == BOOT_SRC_USB)
// 		ret = load_image_by_usb((void *)(uintptr_t)fip_param2.bl32_runaddr, fip_param2.monitor_loadaddr,
// 					fip_param2.bl32_size, retry);
// 	else
// #endif
#if BL2_LOAD_IMAGE_SPLIT
	ret = bl2_load_image_split((void *)(uintptr_t)fip_param2.bl32_runaddr, fip_param2.bl32_loadaddr,
				   fip_param2.bl32_size, retry);
#else
	ret = load_data_from_storage((void *)(uintptr_t)fip_param2.bl32_runaddr,
					 fip_param2.bl32_loadaddr,
					 fip_param2.bl32_size, retry, 1);
#endif
	if (ret < 0) {
		ERROR("load bl32 failed! loadaddr:0x%lx, size:%d, retry:%d\n",
			  fip_param2.bl32_loadaddr, fip_param2.bl32_size, retry);
		return ret;
	}

	crc = crc16_ccitt_with_tag((void *)(uintptr_t)fip_param2.bl32_runaddr, fip_param2.bl32_size);
	if (crc != fip_param2.bl32_cksum) {
		ERROR("bl32_cksum (0x%x/0x%x)\n", crc, fip_param2.bl32_cksum);
		return -1;
	}

	ret = dec_verify_image((void *)(uintptr_t)fip_param2.bl32_runaddr, fip_param2.bl32_size, 0, fip_param1);
	if (ret < 0) {
		ERROR("verify bl32 (%d)\n", ret);
		return ret;
	}

	flush_dcache_range(fip_param2.bl32_runaddr, fip_param2.bl32_size);
	NOTICE("[BL2] Load bl32: run=0x%lx size=0x%x\n",
	       fip_param2.bl32_runaddr, fip_param2.bl32_size);
	return 0;
}

int load_blmcu(int retry)
{
	uint32_t crc;
	int ret = -1;

	INFO("[BL2] blmcu: load=0x%lx run=0x%lx size=0x%x\n", fip_param2.blmcu_loadaddr,
	     fip_param2.blmcu_runaddr, fip_param2.blmcu_size);

	if (!fip_param2.blmcu_runaddr) {
		NOTICE("[BL2] No blmcu\n");
		return 0;
	}

#if BL2_LOAD_IMAGE_SPLIT
	ret = bl2_load_image_split((void *)(uintptr_t)fip_param2.blmcu_runaddr, fip_param2.blmcu_loadaddr,
				   fip_param2.blmcu_size, retry);
#else
	ret = load_data_from_storage((void *)(uintptr_t)fip_param2.blmcu_runaddr,
					 fip_param2.blmcu_loadaddr,
					 fip_param2.blmcu_size, retry, 1);
#endif
	if (ret < 0) {
		ERROR("load blmcu failed! loadaddr:0x%lx, size:%d, retry:%d\n",
			  fip_param2.blmcu_loadaddr, fip_param2.blmcu_size, retry);
		return ret;
	}
	crc = p_rom_api.image_crc((void *)(uintptr_t)fip_param2.blmcu_runaddr, fip_param2.blmcu_size);
	if (crc != fip_param2.blmcu_cksum) {
		ERROR("blmcu_cksum (0x%x/0x%x)\n", crc, fip_param2.blmcu_cksum);
		return -1;
	}

	ret = dec_verify_image((void *)(uintptr_t)fip_param2.blmcu_runaddr, fip_param2.blmcu_size, 0, fip_param1);
	if (ret < 0) {
		ERROR("verify blmcu (%d)\n", ret);
		return ret;
	}

	mmio_write_32(0x28100248, 0x1);
	mmio_write_32(0x05025020, 0x5200080);
	mmio_write_32(0x05025024, 0x5200000);
	mmio_write_32(0x05025018, 0x1fffff);

	NOTICE("[BL2] Load blmcu: run=0x%lx size=0x%x\n",
	       fip_param2.blmcu_runaddr, fip_param2.blmcu_size);

	return 0;
}

#ifdef ENABLE_BURN_BUTTON

int button_usb_down_pressed(void)
{
	// Modify the GPIO configuration as needed!!!!!!!!!
	uint8_t gpio_grp = GPIO_GRP, gpio_pin = GPIO_PIN; // XGPIOB[3];
	NOTICE("gpio_grp = %d gpio_pin = %d\n", gpio_grp, gpio_pin);

	// gpio base addr: gpioa, gpiob, gpioc, gpiod, pwr_gpio;
	uint32_t gpio_base[5] = { 0x03020000, 0x03021000, 0x03022000, 0x03023000, 0x05021000 };
	uint32_t gpio_direction_addr = gpio_base[gpio_grp] + 0x4;
	uint32_t gpio_value_addr = gpio_base[gpio_grp] + 0x50;
	uint32_t val = 0x1;

	/* pinmux config */
	// mmio_write_32(0x03001098, 0x3);

	/* open internel pull up */
	// mmio_write_32(0x05027020, 0x44);

	/* gpio input mode */
	val = mmio_read_32(gpio_direction_addr) & (~(1 << gpio_pin));
	mmio_write_32(gpio_direction_addr, val);

	/* gpio debouncing */
	val = (mmio_read_32(gpio_value_addr) >> gpio_pin) & 0x1;
	NOTICE("key value = %u (key down should be 0)\n", val);
	if (!val) {
		mdelay(10);
		val = (mmio_read_32(gpio_value_addr) >> gpio_pin) & 0x1;
		NOTICE("repeat key value = %u (key down should be 0)\n", val);
		return !val;
	}
	return 0; // pressed:1 unpressed:0
}

int load_uboot(void *image_buf, int retry)
{
	int ret = -1;
	int reading_size = 0;

	reading_size = ROUND_UP(fip_param2.loader_2nd_b_size, BLOCK_SIZE);
	NOTICE("reading_size:%x, addr:=0x%x\n", reading_size, fip_param2.loader_2nd_b_loadaddr);
	ret = load_data_from_storage(image_buf, fip_param2.loader_2nd_b_loadaddr, reading_size, retry, 1);
	if (ret < 0) {
		return -1;
	}
	return 0;
}

#endif

int load_loader_2nd(int retry, uint64_t *loader_2nd_entry)
{
	struct loader_2nd_header *loader_2nd_header = &sram_union_buf.loader_2nd_header;
	uint32_t crc;
	int ret = -1;
	const int cksum_offset =
		offsetof(struct loader_2nd_header, cksum) + sizeof(((struct loader_2nd_header *)0)->cksum);

	enum COMPRESS_TYPE comp_type = COMP_NONE;
	int reading_size;
	void *image_buf;

	INFO("[BL2] loader_2nd: load=0x%lx\n", fip_param2.loader_2nd_loadaddr);

// #ifdef USB_DL_BY_FSBL
// 	if (p_rom_api.get_boot_src() == BOOT_SRC_USB)
// 		ret = load_image_by_usb(loader_2nd_header, fip_param2.loader_2nd_loadaddr, BLOCK_SIZE, retry);
// 	else
// #endif
#if BL2_LOAD_IMAGE_SPLIT
	ret = bl2_load_image_split(loader_2nd_header, fip_param2.loader_2nd_loadaddr, BLOCK_SIZE, retry);
#else
	ret = load_data_from_storage(loader_2nd_header,
					 fip_param2.loader_2nd_loadaddr,
					 BLOCK_SIZE, retry, 1);
#endif
	if (ret < 0) {
		ERROR("load loader 2nd header failed! loadaddr:0x%lx, size:%d, retry:%d\n",
			  fip_param2.loader_2nd_loadaddr, BLOCK_SIZE, retry);
		return ret;
	}
	reading_size = ROUND_UP(loader_2nd_header->size, BLOCK_SIZE);

	INFO("[BL2] loader_2nd: magic=0x%x cksum=0x%x run=0x%lx size=0x%x read=0x%x\n",
	     loader_2nd_header->magic, loader_2nd_header->cksum,
	     loader_2nd_header->runaddr, loader_2nd_header->size, reading_size);

#ifdef ENABLE_BURN_BUTTON
	if (button_usb_down_pressed()) {
		NOTICE("usb_down button pressed.\n");
		mmio_write_32(BOOT_SOURCE_FLAG_ADDR, MAGIC_NUM_USB_DL);
		loader_2nd_header->runaddr = CONFIG_SYS_TEXT_BASE;
		ret = load_uboot((void *)loader_2nd_header->runaddr, retry);
		if (ret < 0) {
			return -1;
		}
		goto done;
	}
#endif
	switch (loader_2nd_header->magic) {
	case LOADER_2ND_MAGIC_LZMA:
		comp_type = COMP_LZMA;
		break;
	case LOADER_2ND_MAGIC_LZ4:
		comp_type = COMP_LZ4;
		break;
	default:
		comp_type = COMP_NONE;
		break;
	}
	if (comp_type) {
		INFO("[BL2] loader_2nd compressed: type=%d (1=LZMA,2=LZ4)\n", comp_type);
		image_buf = (void *)DECOMP_BUF_ADDR;
	} else {
		image_buf = (void *)loader_2nd_header->runaddr;
	}

// #ifdef USB_DL_BY_FSBL
// 	if (p_rom_api.get_boot_src() == BOOT_SRC_USB)
// 		ret = load_image_by_usb(image_buf, fip_param2.loader_2nd_loadaddr, reading_size, retry);
// 	else
// #endif
#if BL2_LOAD_IMAGE_SPLIT
	ret = bl2_load_image_split(image_buf, fip_param2.loader_2nd_loadaddr, reading_size, retry);
#else
	ret = load_data_from_storage(image_buf,
					 fip_param2.loader_2nd_loadaddr,
					 reading_size, retry, 1);
#endif
	if (ret < 0) {
		ERROR("load loader 2nd failed! loadaddr:0x%lx, size:%d, retry:%d\n",
			  fip_param2.loader_2nd_loadaddr, reading_size, retry);
		return ret;
	}
	crc = crc16_ccitt_with_tag(image_buf + cksum_offset, loader_2nd_header->size - cksum_offset);
	if (crc != loader_2nd_header->cksum) {
		ERROR("loader_2nd_cksum (0x%x/0x%x)\n", crc, loader_2nd_header->cksum);
		return -1;
	}

	ret = dec_verify_image(image_buf + cksum_offset, loader_2nd_header->size - cksum_offset,
				   sizeof(struct loader_2nd_header) - cksum_offset, fip_param1);
	if (ret < 0) {
		ERROR("verify loader 2nd (%d)\n", ret);
		return ret;
	}

	time_records->load_loader_2nd_end = read_time_ms();

	time_records->fsbl_decomp_start = read_time_ms();
	if (comp_type) {
		size_t dst_size = DECOMP_DST_SIZE;

		// header is not compressed.
		void *dst = (void *)loader_2nd_header->runaddr;

		memcpy(dst, image_buf, sizeof(struct loader_2nd_header));
		image_buf += sizeof(struct loader_2nd_header);

		ret = decompress(dst + sizeof(struct loader_2nd_header), &dst_size, \
			image_buf, loader_2nd_header->size, comp_type);
		if (ret < 0) {
			ERROR("Failed to decompress loader_2nd (%d/%lu)\n", ret, dst_size);
			return -1;
		}

		reading_size = dst_size;
	}

#ifdef ENABLE_BURN_BUTTON
done:
#endif
	flush_dcache_range(loader_2nd_header->runaddr, reading_size);
	time_records->fsbl_decomp_end = read_time_ms();
	NOTICE("[BL2] Load loader_2nd(u-boot): run=0x%lx size=0x%x\n",
	       loader_2nd_header->runaddr, reading_size);

	*loader_2nd_entry = loader_2nd_header->runaddr + sizeof(struct loader_2nd_header);

	return 0;
}


#ifdef NO_USE
//#ifdef	BOOT_FROM_EMMC
#define OEM_INFO_MAX_BYTE_SIZE	256
int load_oem_info(void)
{
	static int is_emmc_init = 0;
	int ret;
	char oem_info[EMMC_BLOCK_SIZE] __attribute__((aligned(EMMC_BLOCK_SIZE)));
	uint8_t dram_size_GB = 0;

	if (is_emmc_init == 0) {
		bm_emmc_init();
		is_emmc_init = 1;
	}

	/* OEM information is save in eMMC BOOT2 partition
	 * @para buf: Must be aligned EMMC_BLOCK_SIZE
	 * @para size: Must be greater than 512
	 */
	ret = emmc_boot2_read_blocks(0, (uintptr_t)oem_info, EMMC_BLOCK_SIZE);
	if (ret < 0)
		return -1;

	/* Write ddr size into OEM */
	dram_size_GB = (uint8_t)((usys0_cap_in_mbyte + usys1_cap_in_mbyte) / 1024);

	if (dram_size_GB != ((uint8_t)oem_info[0xF0])) {
		oem_info[0xF0] = (dram_size_GB & 0xFF);
		NOTICE("Rewrite ddr size into OEM, ddr_size = %d GB\n", oem_info[0xF0]);
		ret = emmc_boot2_write_blocks(0, (uintptr_t)oem_info, EMMC_BLOCK_SIZE);
		if (ret < 0)
			return -1;
	}

	/* Write OEM information to the last OEM_INFO_MAX_BYTE_SIZE bytes of RTC SRAM */
	for (int i = 0; i < OEM_INFO_MAX_BYTE_SIZE; i ++)
		mmio_write_8(OEM_INFO_RTC_SRAM_ADDR+i, oem_info[i]);

	NOTICE("Load OEM info end.\n");

// #define FSBL_PRINT_OEM_INFORMATION
#ifdef FSBL_PRINT_OEM_INFORMATION
	NOTICE("OEM info: \n");
	NOTICE("  SN0	: %s.\n", &oem_info[0x00]);	//SN0
	NOTICE("  SN1	: %s.\n", &oem_info[0x20]);	//SN1
	NOTICE("  MAC0	: %02x:%02x:%02x:%02x:%02x:%02x\n",
			oem_info[0x40],oem_info[0x41],oem_info[0x42],oem_info[0x43],oem_info[0x44],oem_info[0x45]);	//MAC0
	NOTICE("  MAC1	: %02x:%02x:%02x:%02x:%02x:%02x\n",
			oem_info[0x50],oem_info[0x51],oem_info[0x52],oem_info[0x53],oem_info[0x54],oem_info[0x55]);	//MAC1
	NOTICE("  product type	: %s.\n", &oem_info[0x60]);	//product type
	NOTICE("  module type	: %s.\n", &oem_info[0x70]);	//module type
	NOTICE("  inter flag	: %d.\n", oem_info[0x80]);	//interface flag
	NOTICE("  aging flag	: %d.\n", oem_info[0x81]);	//aging flag
	NOTICE("  vendor	: %s.\n", &oem_info[0x90]);		//vendor
	NOTICE("  dts type	: %s.\n", &oem_info[0xA0]);		//dts type
	NOTICE("  hw version	: %s.\n", &oem_info[0xC0]);	//hw version
	NOTICE("  produce	: %s.\n", &oem_info[0xD0]);		//product
	NOTICE("  chip		: %s.\n", &oem_info[0xE0]);		//chip
	NOTICE("  ddr size	: %s.\n", &oem_info[0xF0]);		//ddr size

	/* readback check*/
	for (int i = 0; i < OEM_INFO_MAX_BYTE_SIZE; i ++) {
		if (oem_info[i] != mmio_read_8(OEM_INFO_RTC_SRAM_ADDR+i)) {
			ERROR("cmp err %d. \n", i);
			break;
		}
	}
	NOTICE("OEM info readback check OK.\n");
#endif
	return 0;
}
#endif

void fip_src_check(void)
{
	if (p_rom_api.get_boot_src() != BOOT_SRC_RTC_NOR)
		return;

	NOTICE("Waiting for boot image in position\n");
	while (1) {
		if(mmio_read_32(PCIE_BOOT_REG) & 0x10) {
			NOTICE("The image is in position\n");
			mmio_clrbits_32(PCIE_BOOT_REG, 0x10);
			break;
		}

		feed_dog();
		mdelay(100);
	}
}

int load_rest(void)
{
	int retry = 0;
	enum boot_src cur_boot_src;
	uint64_t monitor_entry = MONITOR_RUNADDR;
	// uint64_t monitor_entry = 0;
	uint64_t loader_2nd_entry = 0x80200000 + sizeof(struct loader_2nd_header);

	// Init sys PLL and switch clocks to PLL
	sys_pll_init();

	//get current boot source
	cur_boot_src = p_rom_api.get_boot_src();

	switch (cur_boot_src) {
	case BOOT_SRC_SPI_NOR:
		cv_dw_spinor_init();
		break;
	case BOOT_SRC_RTC_NOR:
		break;
	case BOOT_SRC_EMMC:
		bm_emmc_init(); //reinit eMMC
		break;
	default:
		// TODO: nand set clk to 75M first
		cv_spi_nand_set_freq(1, 1, 0);
		break;
	}

retry_from_flash:
	for (retry = 0; retry < p_rom_api.get_number_of_retries(); retry++) {
		// if (load_user_param_and_logo(retry) < 0)
		// 	continue;
		if (cur_boot_src != BOOT_SRC_USB && cur_boot_src != BOOT_SRC_UART && cur_boot_src != BOOT_SRC_SD) {
			if (load_user_param_and_logo(retry) < 0)
				continue;
		}

		if (load_blcp_2nd(retry) < 0)
			continue;

		if (load_monitor(retry, &monitor_entry) < 0)
			continue;

		if (load_bl32(retry) < 0)
			continue;

		if (load_loader_2nd(retry, &loader_2nd_entry) < 0)
			continue;

		if (load_blmcu(retry) < 0)
			continue;

		break;
	}

	if (retry >= p_rom_api.get_number_of_retries()) {
		switch (p_rom_api.get_boot_src()) {
		case BOOT_SRC_UART:
		case BOOT_SRC_SD:
		case BOOT_SRC_USB:
			WARN("DL cancelled. Load flash. (%d).\n", retry);
			// Continue to boot from flash if boot from external source
			p_rom_api.flash_init();
			goto retry_from_flash;
		default:
			ERROR("Failed to load rest (%d).\n", retry);
			plat_panic_handler();
		}
	}

	sync_cache();
	console_flush();

	// switch_rtc_mode_2nd_stage();

	INFO("[BL2] entries: monitor(BL31)=0x%lx loader_2nd=0x%lx\n", monitor_entry, loader_2nd_entry);
	if (monitor_entry) {
		NOTICE("[BL2] Jump to BL31 @0x%lx\n", monitor_entry);
		jump_to_monitor(monitor_entry, loader_2nd_entry);
	} else {
		NOTICE("[BL2] Jump to loader_2nd @0x%lx\n", loader_2nd_entry);
		jump_to_loader_2nd(loader_2nd_entry);
	}

	return 0;
}
