/* Forced into the test-only copy of every engine translation unit. Include
   the CRT declarations before redirecting C heap calls (including MSVC). */
#include <stdlib.h>
void *stt_test_malloc(size_t);
void *stt_test_calloc(size_t,size_t);
void *stt_test_realloc(void *,size_t);
void stt_test_free(void *);
#define malloc stt_test_malloc
#define calloc stt_test_calloc
#define realloc stt_test_realloc
#define free stt_test_free
