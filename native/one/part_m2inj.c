/* m2inj.c as a function of the one payload (ps5fg.c), with its game-version check hook (M2INJ_VERIFY) */
#include <stdint.h>
#define M2INJ_VERIFY one_verify_game /* ps5fg.c (checks.inc): the game-version check before any write */
#define M2INJ_PATCH one_patch_game   /* ps5fg.c (patches.inc): the game patches switched on, before the check */
#define M2INJ_LOG one_log_line       /* ps5fg.c: m2inj's lines in the loader log too (players read that file) */
#define M2INJ_CAVE one_cave_reghook  /* ps5fg.c (cave.inc): the reghook blob's place, around other mods (v0.6) */
uintptr_t one_cave_reghook(int pid, uintptr_t base);
#define M2INJ_HOOK2_AT one_cave_hook2  /* ps5fg.c (cave.inc): the second allocator's hook, placed on its own (0 = left out) */
uintptr_t one_cave_hook2(int pid, uintptr_t base);
#define M2INJ_DATA one_reg_data    /* ps5fg.c (cave.inc): reg_shared's place in this launch's layout (v0.7) */
uintptr_t one_reg_data(int pid, uintptr_t base);
#define M2INJ_CLAIM one_cave_claim /* ps5fg.c (cave.inc): our later pieces' places claimed after the game check */
void one_cave_claim(int pid, uintptr_t base);
#define main m2inj_main
int m2inj_main(void);
#include "m2inj.c"
#undef main
/* the blob's size, for cave.inc's layout (ps5fg.c cannot include reghook_blob.h: one copy of the blob) */
unsigned one_reghook_len(void);
unsigned one_reghook_len(void) { return reghook_blob_len; }
/* the blob's two parts (fork): the registration hook (its code up to reghook.ld's reg_entry_end) and hook2 */
unsigned one_reghook_entry_len(void);
unsigned one_reghook_entry_len(void) { return REGHOOK_ENTRY_LEN; }
unsigned one_hook2_len(void);
unsigned one_hook2_len(void) { return reghook_blob_len > REG_HOOK2_OFF ? reghook_blob_len - REG_HOOK2_OFF : 0; }
/* the blob's bytes, for cave.inc: telling our own launch hook's bytes from another tool's */
const unsigned char *one_reghook_bytes(void);
const unsigned char *one_reghook_bytes(void) { return reghook_blob; }
