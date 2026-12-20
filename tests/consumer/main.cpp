#include <statelesstype.h>

#if STT_VERSION < 0x000100
#error Missing design API
#endif
#if defined(EXPECT_SHARED) != defined(STT_USE_SHARED)
#error Incorrect import definitions
#endif

int main() {
    stt_font_config cfg = stt_design_config(NULL, 0);
    stt_bytes empty = {NULL, 0};
    const stt_face *face = NULL;
    return cfg.hint != STT_HINT_NONE || stt_face_create(empty, 0, &face) == STT_OK;
}
