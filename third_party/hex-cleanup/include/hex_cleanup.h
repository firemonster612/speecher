// Runs the schema-3 cleanup tagger and installs its model bundle.
#ifndef HEX_CLEANUP_H
#define HEX_CLEANUP_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HexCleanup HexCleanup;
typedef struct HexCleanupOptions {
    int punctuated;           /* 1: qwen3 policy, 0: parakeet policy */
    int remove_fillers;       /* 0: keep every word */
    int write_digits;         /* 0: disable inverse text normalization */
    const char *const *protected_terms;
    size_t protected_count;
    unsigned deadline_ms;
} HexCleanupOptions;

/* All strings are UTF-8. Free returned strings with hex_cleanup_free_string.
   error may be NULL. Treat a handle as single-threaded. */
HexCleanup *hex_cleanup_load(const char *model_dir, char **error);
int hex_cleanup_run(HexCleanup *model, const char *text, const HexCleanupOptions *options,
                    char **out, char **error);
int hex_cleanup_install(const char *zip_path, const char *dest_dir, char **error);
void hex_cleanup_free(HexCleanup *model);
void hex_cleanup_free_string(char *text);

#ifdef __cplusplus
}
#endif

#endif
