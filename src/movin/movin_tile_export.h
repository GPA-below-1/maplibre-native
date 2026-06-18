#ifndef MOVIN_TILE_EXPORT_H
#define MOVIN_TILE_EXPORT_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── A. Decoded-geometry pull (replaces queryRenderedFeatures) ──────────────
 * Read the already-decoded vector-tile geometry cache held by the tile worker
 * (off the render thread). One callback per feature: coordinates are handed
 * over as a raw double* — zero JSON, zero channel, zero copy (the pointer
 * aliases a native-internal buffer valid only until the callback returns, so
 * the Rust side ingests it into its own LocalGraph in place).
 * Target for a 30k-vertex viewport: < 1ms (sub-millisecond closed loop). */
typedef void (*MovinFeatureCb)(
    void*         user,
    const double* lnglat_pairs,   /* lng,lat interleaved */
    int32_t       point_count,
    int32_t       layer,          /* OMT layer attribute; default 0 */
    int32_t       brunnel,        /* 0=none 1=bridge 2=tunnel */
    int32_t       road_class      /* OMT class enum mapping */
);

/* Returns the number of features delivered; < 0 = error code. map_ptr is
 * provided by the flutter-maplibre plugin fork. */
int32_t movin_query_road_features(
    void*       map_ptr,
    const char* source_layer,     /* "transportation" (OMT) */
    double min_lng, double min_lat,
    double max_lng, double max_lat,
    MovinFeatureCb cb, void* user);

/* ── B. Custom-layer registration (active-line GPU render) ───────────────────
 * provider is invoked on the render thread once per frame and returns the
 * shared Mercator vertex buffer (x,y interleaved, f32, EPSG:3857 world
 * coordinates). The layer is inserted before before_layer_id (the first symbol
 * layer → below labels). The render side transforms with the current frame's
 * projection matrix on the GPU, so camera movement (including free-draw, which
 * does not lock the camera) needs no CPU reprojection.
 * GLES (Android) / Metal (iOS) backends. */
typedef int32_t (*MovinVertexProvider)(
    void*          user,
    const float**  out_xy_mercator,
    int32_t*       out_count);    /* vertex count (pair count) */

int32_t movin_register_active_line_layer(
    void*       map_ptr,
    const char* layer_id,
    const char* before_layer_id,
    MovinVertexProvider provider, void* user);

int32_t movin_unregister_layer(void* map_ptr, const char* layer_id);

#ifdef __cplusplus
}
#endif
#endif /* MOVIN_TILE_EXPORT_H */
