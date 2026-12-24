#ifndef IMS_PATCH_H
#define IMS_PATCH_H

#include <stddef.h>

#define IMS_RRM_SIZE            4787852U

#define IMS_PATCH_APPLIED       1
#define IMS_PATCH_ALREADY       0
#define IMS_PATCH_ERR_MISMATCH  (-1)
#define IMS_PATCH_ERR_WRITE     (-2)

/* The home-domain patch is applied only when this is set; otherwise its site is reverted to
   the stock bytes. Set from the dial mode: sip-learned = 1. */
extern int g_ims_patch_home_domain;

/* The RTCP-bandwidth patch is applied only when this is set. Set from data/rtcp-bw-<carrier id>. */
extern int g_ims_patch_rtcp_bw;

/* Applies the byte patches still missing and, on the verified OS 10.3.3.3216 image, the MT SMS
   In-Reply-To shim. 1 if it changed bytes, 0 if all are there already, -1 and no change if a
   two-byte site holds neither the stock nor the patched bytes. */
int ims_patch_buffer(unsigned char *buf, size_t len);

/* Writes dst as the patched src. 1 when written, 0 when src already carries the patches (dst is
   left alone), -1 if src is not the known build, -2 on write error. src and dst may be the same file. */
int ims_patch_file(const char *src, const char *dst);

/* Path ims_rrm should be started from: /radio/bin/ims_rrm, which resolves to a patched copy (ours,
   rebuilt if a reinstall emptied it, or another addon's) or is stock on an unknown build.
   Our own copy instead if the link to it can't be made. */
const char *ims_rrm_binary(void);

#ifdef IMS_PATCH_HOST_TEST
void ims_patch_test_set_system_path(const char *path);
void ims_patch_test_set_stock_sha256(const unsigned char sha256[32]);
void ims_patch_test_set_unlink_cb(int (*cb)(const char *path));
void ims_patch_test_set_rename_cb(int (*cb)(const char *oldpath, const char *newpath));
#endif

#endif /* IMS_PATCH_H */
