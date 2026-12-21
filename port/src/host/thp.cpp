// THP movie video decoding. The SDK's THPDec is hand-written paired-single
// assembly that cannot be lowered; the renderer bridge decodes frames with
// Aurora's portable decoder into the same GX I8-tiled planes. THPAudio is
// plain C and runs as guest code.
#include "host.hpp"

using namespace xdh;

XDG void xdg_THPInit() {}  // the game ignores the result

XDG s32 xdg_THPVideoDecode(u32 frame, u32 tile_y, u32 tile_u, u32 tile_v, u32 /*work*/)
{
    return render_thp_decode(frame, tile_y, tile_u, tile_v);
}
