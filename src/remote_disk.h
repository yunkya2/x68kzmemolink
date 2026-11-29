/*
 * Copyright (c) 2026 Yuichi Nakamura (@yunkya2)
 *
 * The MIT License (MIT)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#ifndef MEMOLINK_REMOTE_DISK_H
#define MEMOLINK_REMOTE_DISK_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

/****************************************************************************
 * Pre-processor Definitions and Types
 ****************************************************************************/

#define ML_REMOTE_PAGES 32
#define ML_PAGE_DATA 496

/* Maximum number of remote drives. The unit number is 3 bits wide in the
 * command byte, so this cannot exceed 8.
 */
#define ML_REMOTE_MAX 8
#define ML_SMB_MAX 7

_Static_assert(ML_SMB_MAX < ML_REMOTE_MAX,
               "the tools drive needs one remote unit");

_Static_assert(ML_REMOTE_MAX >= 1 && ML_REMOTE_MAX <= 8,
               "ML_REMOTE_MAX must be 1..8");

/* "X68Z"; must match VD_SIGNATURE in vd_scsi.h */
#define VD_SIGNATURE_BYTES "X68Z"

/* Synchronous dispatch; called by the USB task, serialized by network.c. */
typedef int (*ml_dispatch_fn)(uint8_t service, uint8_t *, size_t, uint8_t *);

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/* Lends the request and response buffers (ML_PAGE_DATA * ML_REMOTE_PAGES bytes
 * each) to the ZUSB transport. Any request being received and the response
 * held for the SCSI channel are dropped, so call it at the start of each ZUSB
 * request.
 */
void ml_remote_borrow_buffers(uint8_t **req, uint8_t **resp);

int ml_remote_read(uint32_t sector, uint8_t data[512], unsigned units);

int ml_remote_write(uint32_t sector, const uint8_t data[512],
                    ml_dispatch_fn dispatch);

/* Fills data with the sector of the first remote drive's HUMAN.SYS; data is
 * left as it is (zero) if the file cannot be read.
 */
void ml_remote_human_read(uint32_t sector, uint8_t data[512], bool boot_wait);

unsigned ml_remote_units(void);
unsigned ml_remote_smb_units(void);
int ml_remote_smb_service(uint8_t *in, size_t length, uint8_t *out);
int ml_remote_error_response(uint8_t command, uint8_t *out, int8_t error);
bool ml_remote_tools_enabled(void);

/* Network setup commands (scan, enumeration, live mount and apply). They run
 * by the network task and block until done (VD_* types: vd_command.h).
 * Return VDERR_*.
 */
struct cmd_setconfig;
struct res_wifi_scan;
struct res_smb_enum;
struct cmd_smb_list;
struct res_smb_list;
int ml_network_wifi_scan(struct res_wifi_scan *res);
int ml_network_smb_enum(struct res_smb_enum *res);
int ml_network_smb_list(const struct cmd_smb_list *cmd, struct res_smb_list *res);
int ml_network_mount(struct cmd_setconfig *cmd);
int ml_network_apply(unsigned group);

/* Runs a service 2 request on its dedicated task and returns the response
 * size. Returns 0 if that worker is unavailable, without borrowing buffers.
 */
bool ml_network_wifi_initialized(void);
bool ml_network_ensure_wifi_init(void);
int ml_network_net_request(uint8_t *request, size_t length, uint8_t *response);

/* Connection state of the remote drives: VD_NET_* in vd_command.h */
unsigned ml_remote_state(void);
unsigned ml_remote_phase(void);

/* Sets *local to the current time obtained from the SMB server (seconds
 * since 1970, shifted by the TADJUST setting). Returns false if the time has
 * not been obtained.
 */
bool ml_remote_time(time_t *local);
void ml_network_task(void *unused);

/* Service 1 (remote drive) handler; see service.h */
int ml_remote_drive_service(uint8_t *request, size_t length,
                            uint8_t *response);

#endif
