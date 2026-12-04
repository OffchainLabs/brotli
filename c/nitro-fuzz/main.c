#include "brotli/shared_dictionary.h"
#include <assert.h>
#include <brotli/encode.h>
#include <dlfcn.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BUFFER (1024 * 1024 * 100)

struct Impl {
  void *lib;
  __typeof__(BrotliEncoderCompressStream) *BrotliEncoderCompressStream;
  __typeof__(BrotliEncoderCreateInstance) *BrotliEncoderCreateInstance;
  __typeof__(BrotliEncoderDestroyInstance) *BrotliEncoderDestroyInstance;
  __typeof__(BrotliEncoderSetParameter) *BrotliEncoderSetParameter;
  __typeof__(BrotliEncoderMaxCompressedSize) *BrotliEncoderMaxCompressedSize;
  __typeof__(BrotliEncoderIsFinished) *BrotliEncoderIsFinished;
  __typeof__(BrotliEncoderAttachPreparedDictionary)
      *BrotliEncoderAttachPreparedDictionary;
  __typeof__(BrotliEncoderPrepareDictionary) *BrotliEncoderPrepareDictionary;
  __typeof__(BrotliEncoderDestroyPreparedDictionary)
      *BrotliEncoderDestroyPreparedDictionary;

  uint8_t buffer[MAX_BUFFER];
  size_t nbuffer;
  bool success;
  BrotliEncoderPreparedDictionary *dict;
};
typedef struct Impl Impl;

static Impl *impl_open(const char *path) {
  void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  static const uint8_t dict_data[] = {
#include "stylus-program-11.lz.inc"
  };

  if (!lib) {
    fprintf(stderr, "failed to open: %s (%s)\n", path, dlerror());
    abort();
  }

  Impl *impl = calloc(1, sizeof(Impl));
  if (!impl) {
    abort();
  }
  impl->lib = lib;

#define READSYM(NAME)                                                          \
  do {                                                                         \
    impl->NAME = dlsym(lib, #NAME);                                            \
    if (!impl->NAME) {                                                         \
      fprintf(stderr, "failed to dlsym %s (%s)\n", #NAME, dlerror());          \
      abort();                                                                 \
    }                                                                          \
  } while (0)

  READSYM(BrotliEncoderCreateInstance);
  READSYM(BrotliEncoderCompressStream);
  READSYM(BrotliEncoderDestroyInstance);
  READSYM(BrotliEncoderSetParameter);
  READSYM(BrotliEncoderMaxCompressedSize);
  READSYM(BrotliEncoderIsFinished);
  READSYM(BrotliEncoderAttachPreparedDictionary);
  READSYM(BrotliEncoderPrepareDictionary);
  READSYM(BrotliEncoderDestroyPreparedDictionary);

  impl->dict = impl->BrotliEncoderPrepareDictionary(
      BROTLI_SHARED_DICTIONARY_RAW, sizeof(dict_data), dict_data, 11, NULL,
      NULL, NULL);
  if (!impl->dict) {
    fputs("failed to prepare dictionary\n", stderr);
    abort();
  }

  return impl;
}

static void impl_destroy(Impl **self) {
  if (!self || !*self || !(*self)->lib || !(*self)->dict) {
    abort();
  }
  (*self)->BrotliEncoderDestroyPreparedDictionary((*self)->dict);
  if (dlclose((*self)->lib)) {
    fprintf(stderr, "failed to close lib (%s)\n", dlerror());
    abort();
  }
  free(*self);
  *self = NULL;
}

static Impl *current = NULL;
static Impl *new = NULL;

int LLVMFuzzerInitialize(int *argc, char ***argv) {
  current = impl_open(BROTLI_PINNED_LIB_PATH);
  new = impl_open(BROTLI_NEW_LIB_PATH);
  return 0;
}

static uint8_t read_u8(const uint8_t *data, size_t *size) {
  if (!data || !size) {
    abort();
  }

  if (*size < 1) {
    return 0;
  }

  *size -= 1;
  return data[*size];
}

static uint8_t read_u8_in(const uint8_t *data, size_t *size, uint8_t min,
                          uint8_t max) {
  uint8_t output = read_u8(data, size);
  uint8_t range = max - min;
  if (range != UINT8_MAX) {
    // Pretty sure this is biased, but it's how FDP does it.
    output %= range + 1;
  }
  return output + min;
}

static bool read_bool(const uint8_t *data, size_t *size) {
  return read_u8_in(data, size, 0, 1) != 0;
}

typedef struct Params {
  uint32_t quality;
  uint32_t window_size;
  bool go_compression_bound;
  bool expand;
  bool dictionary;
} Params;

static void print_params(const Params *const params) {
  fprintf(stderr,
          "quality = %" PRIu32 "\nwindow size = %" PRIu32
          "\nbound = %s\nexpand = %s\ndictionary = %s\n",
          params->quality, params->window_size,
          params->go_compression_bound ? "go" : "rust",
          params->expand ? "yes" : "no", params->dictionary ? "yes" : "no");
}

static void read_params(Params *params, const uint8_t *data, size_t *size) {
  params->dictionary = read_bool(data, size);

  static_assert(BROTLI_MAX_QUALITY <= UINT8_MAX, "BROTLI_MAX_QUALITY");
  params->quality =
      read_u8_in(data, size, BROTLI_MIN_QUALITY, BROTLI_MAX_QUALITY);

  static_assert(BROTLI_MAX_WINDOW_BITS <= UINT8_MAX, "BROTLI_MAX_WINDOW_BITS");
  params->window_size =
      read_u8_in(data, size, BROTLI_MIN_WINDOW_BITS, BROTLI_MAX_WINDOW_BITS);

  params->go_compression_bound = read_bool(data, size);

  params->expand = read_bool(data, size);
  if (params->quality < 4 || params->quality > 9) {
    // Only expand where it matters. In other qualities, the size_hint doesn't
    // affect the choice of hasher.
    params->expand = false;
  }
}

// size_hint must be >= 1 << 20. With the whole input passed in a single
// FINISH call, size_hint is exactly the input length.
#define EXPAND_SIZE (1u << 20)
static uint8_t expanded[EXPAND_SIZE];

static size_t expand_input(const uint8_t *data, size_t size) {
  for (size_t i = 0; i < EXPAND_SIZE; ++i) {
    expanded[i] = size ? data[i % size] ^ (uint8_t)(i / size) : (uint8_t)i;
  }
  return EXPAND_SIZE;
}

/// Determines the maximum size a brotli compression could be.
/// Note: assumes the user never calls "flush" except during "finish" at the
/// end.
static size_t compression_bound_rs(Impl *impl, size_t len, uint32_t level) {
  size_t bound = impl->BrotliEncoderMaxCompressedSize(len);
  if (level <= 2) {
    size_t new_bound = len + (len >> 10) * 8 + 64;
    bound = new_bound > bound ? new_bound : bound;
  }
  return bound;
}

static size_t compression_bound_go(size_t len) {
  return len + (len >> 10) * 8 + 64;
}

static void test_impl(Impl *impl, Params *params, const uint8_t *data,
                      size_t size) {
  impl->nbuffer = 0;
  impl->success = false;

  BrotliEncoderState *state =
      impl->BrotliEncoderCreateInstance(NULL, NULL, NULL);
  if (!state) {
    abort();
  }

  BROTLI_BOOL result = impl->BrotliEncoderSetParameter(
      state, BROTLI_PARAM_QUALITY, params->quality);
  if (BROTLI_TRUE != result) {
    abort();
  }

  result = impl->BrotliEncoderSetParameter(state, BROTLI_PARAM_LGWIN,
                                           params->window_size);
  if (BROTLI_TRUE != result) {
    abort();
  }

  if (params->dictionary) {
    result = impl->BrotliEncoderAttachPreparedDictionary(state, impl->dict);
    if (BROTLI_TRUE != result) {
      abort();
    }
  }

  size_t available_out =
      params->go_compression_bound
          ? compression_bound_go(size)
          : compression_bound_rs(impl, size, params->quality);

  if (available_out > MAX_BUFFER) {
    // Input is too large, so we fail to compress. Not an error, so no abort.
    impl->BrotliEncoderDestroyInstance(state);
    return;
  }

  uint8_t *next_out = impl->buffer;
  result = impl->BrotliEncoderCompressStream(state, BROTLI_OPERATION_FINISH,
                                             &size, &data, &available_out,
                                             &next_out, &impl->nbuffer);

  impl->success = BROTLI_TRUE == result &&
                  BROTLI_TRUE == impl->BrotliEncoderIsFinished(state);

  impl->BrotliEncoderDestroyInstance(state);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (!current || !new) {
    abort();
  }

  Params params = {0};
  read_params(&params, data, &size);

  if (params.expand) {
    size = expand_input(data, size);
    data = expanded;
  }

  test_impl(current, &params, data, size);
  test_impl(new, &params, data, size);

  bool matches = true;
  if (current->success != new->success) {
    fprintf(stderr, "success: %d (current) != %d (new)\n", current->success,
            new->success);
    matches = false;
  }

  if (matches && !current->success) {
    return 0;
  }

  if (current->nbuffer != new->nbuffer) {
    fprintf(stderr, "nbuffer: %zu (current) != %zu (new)\n", current->nbuffer,
            new->nbuffer);
    matches = false;
  }
  size_t min_len =
      current->nbuffer < new->nbuffer ? current->nbuffer : new->nbuffer;
  if (0 != memcmp(current->buffer, new->buffer, min_len)) {
    fputs("buffers do not match\n", stderr);
    matches = false;
  }
  if (matches) {
    return 0;
  } else {
    print_params(&params);
    abort();
  }
}
