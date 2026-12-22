// Runs the schema-3 cleanup tagger, installs its model bundle, and tells
// voices apart.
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

/* Voice embeddings, by 3D-Speaker's CAM++. embed writes hex_voices_size floats,
   a unit vector: the closer two are, the likelier they are one person. samples
   are mono 16 kHz, -1 to 1. Non-zero when there are under 0.4 s of them. A
   handle may be used by several threads. */
typedef struct HexVoices HexVoices;
HexVoices *hex_voices_load(const char *model_file, char **error);
size_t hex_voices_size(const HexVoices *voices);
int hex_voices_embed(const HexVoices *voices, const float *samples, size_t count, float *out);
void hex_voices_free(HexVoices *voices);

#ifdef __cplusplus
}
#endif

#endif
