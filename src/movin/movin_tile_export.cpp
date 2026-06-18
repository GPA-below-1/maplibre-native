// movin_tile_export.cpp — C-API for the movin Flutter app (plan §5.2).
//
// Implements two capabilities:
//   A. movin_query_road_features — pull decoded road geometry from the
//      native map's rendered tile cache (bypasses MethodChannel JSON).
//   B. movin_register_active_line_layer / movin_unregister_layer — GPU
//      render the active line via a CustomLayerHost (GLES for PR-4b;
//      iOS Metal is stubbed to return -1).
//
// All three symbols are extern "C" with default visibility so
// dlsym(RTLD_DEFAULT) can resolve them at runtime (plan §5.3).

#include "movin_tile_export.h"

#include <mbgl/map/map.hpp>
#include <mbgl/style/style.hpp>
#include <mbgl/style/layers/custom_layer.hpp>
#include <mbgl/renderer/query.hpp>
#include <mbgl/util/geo.hpp>
#include <mbgl/util/feature.hpp>
#include <mbgl/util/geometry.hpp>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

// Platform-specific includes for the native map view wrapper.
#if defined(__ANDROID__)
#include "../../platform/android/MapLibreAndroid/src/cpp/native_map_view.hpp"
#elif defined(__APPLE__)
// iOS: MLNMapView access via the private category.
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
// Forward-declare; the actual import happens in the .mm companion if needed.
#endif
#endif

// ── Helpers ──────────────────────────────────────────────────────────────────

namespace {

// Map OMT `class` string → the integer enum expected by the Rust engine.
// Matches the RoadClass enum in rust/src/core/graph/local_graph.rs.
int32_t classify_road(const std::string& cls) {
    if (cls == "motorway")     return 0;
    if (cls == "trunk")        return 1;
    if (cls == "primary")      return 2;
    if (cls == "secondary")    return 3;
    if (cls == "tertiary")     return 4;
    if (cls == "minor")        return 5;
    if (cls == "service")      return 6;
    if (cls == "track")        return 7;
    if (cls == "path")         return 8;
    if (cls == "raceway")      return 9;
    if (cls == "motorway_link") return 10;
    if (cls == "trunk_link")    return 11;
    if (cls == "primary_link")  return 12;
    if (cls == "secondary_link") return 13;
    if (cls == "tertiary_link") return 14;
    return 5; // default → minor
}

// Map OMT `brunnel` string → integer.
int32_t classify_brunnel(const std::string& b) {
    if (b == "bridge")  return 1;
    if (b == "tunnel")  return 2;
    return 0; // none
}

// Extract a string property from a Feature's PropertyMap, or "".
std::string string_prop(const mbgl::PropertyMap& props, const char* key) {
    auto it = props.find(key);
    if (it == props.end()) return {};
    if (it->second.is<std::string>()) return it->second.get<std::string>();
    return {};
}

// Extract an int64 property, or default.
int64_t int_prop(const mbgl::PropertyMap& props, const char* key, int64_t def = 0) {
    auto it = props.find(key);
    if (it == props.end()) return def;
    if (it->second.is<int64_t>()) return it->second.get<int64_t>();
    if (it->second.is<uint64_t>()) return static_cast<int64_t>(it->second.get<uint64_t>());
    if (it->second.is<double>()) return static_cast<int64_t>(it->second.get<double>());
    return def;
}

// Deliver a single LineString to the Rust callback.
void deliver_line(const mbgl::LineString<double>& ls,
                  int32_t layer, int32_t brunnel, int32_t road_class,
                  MovinFeatureCb cb, void* user) {
    if (ls.size() < 2) return;
    // Build interleaved lng,lat array.
    std::vector<double> pairs;
    pairs.reserve(ls.size() * 2);
    for (const auto& pt : ls) {
        pairs.push_back(pt.x); // lng
        pairs.push_back(pt.y); // lat
    }
    cb(user, pairs.data(), static_cast<int32_t>(ls.size()),
       layer, brunnel, road_class);
}

} // anonymous namespace

// ── A. Decoded-geometry pull ─────────────────────────────────────────────────

extern "C"
__attribute__((visibility("default")))
int32_t movin_query_road_features(
    void*       map_ptr,
    const char* source_layer,
    double min_lng, double min_lat,
    double max_lng, double max_lat,
    MovinFeatureCb cb, void* user)
{
    if (!map_ptr || !source_layer || !cb) return -1;

    const std::string srcLayer(source_layer);

#if defined(__ANDROID__)
    // On Android, map_ptr is a NativeMapView* (the JNI peer).
    auto* nativeView = static_cast<mbgl::android::NativeMapView*>(map_ptr);
    auto& map = nativeView->getMap();

    // Convert bbox corners to screen coordinates.
    auto tl = map.pixelForLatLng(mbgl::LatLng{max_lat, min_lng});
    auto br = map.pixelForLatLng(mbgl::LatLng{min_lat, max_lng});
    mbgl::ScreenBox box{tl, br};

    // Query rendered features in the bbox — at the C++ level this returns
    // Feature objects directly (no JSON, no MethodChannel).
    mbgl::RenderedQueryOptions opts;
    auto features = nativeView->getRendererFrontend().queryRenderedFeatures(box, opts);
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    // iOS stub — query not yet implemented (Metal follow-up).
    // Return 0 features so the Rust side falls back to HTTP-MVT.
    (void)min_lng; (void)min_lat; (void)max_lng; (void)max_lat;
    (void)cb; (void)user; (void)srcLayer;
    return 0;
#else
    return -2; // unsupported platform
#endif

#if defined(__ANDROID__)
    int32_t count = 0;
    for (const auto& f : features) {
        if (f.sourceLayer != srcLayer) continue;

        const auto& props = f.properties;
        int32_t layer_val   = static_cast<int32_t>(int_prop(props, "layer", 0));
        int32_t brunnel_val = classify_brunnel(string_prop(props, "brunnel"));
        int32_t class_val   = classify_road(string_prop(props, "class"));

        // Handle both LineString and MultiLineString geometry variants.
        f.geometry.match(
            [&](const mbgl::LineString<double>& ls) {
                deliver_line(ls, layer_val, brunnel_val, class_val, cb, user);
                ++count;
            },
            [&](const mbgl::MultiLineString<double>& mls) {
                for (const auto& ls : mls) {
                    deliver_line(ls, layer_val, brunnel_val, class_val, cb, user);
                    ++count;
                }
            },
            [](const auto&) { /* skip non-line geometry */ }
        );
    }
    return count;
#endif
}

// ── B. Custom Layer (GLES) ──────────────────────────────────────────────────

#if defined(__ANDROID__)

namespace {

/// State for the active-line custom layer. Stores the vertex provider callback
/// and user pointer supplied by the Rust engine at registration time.
struct ActiveLineHost : public mbgl::style::CustomLayerHost {
    MovinVertexProvider provider;
    void* provider_user;

    // GL shader program and uniform locations (compiled on initialize).
    unsigned int program = 0;
    int u_matrix = -1;
    int u_color = -1;
    int a_pos = -1;

    ActiveLineHost(MovinVertexProvider p, void* u) : provider(p), provider_user(u) {}

    void initialize() override;
    void render(const mbgl::style::CustomLayerRenderParameters& params) override;
    void contextLost() override { program = 0; }
    void deinitialize() override;
};

} // anonymous namespace

#endif // __ANDROID__

extern "C"
__attribute__((visibility("default")))
int32_t movin_register_active_line_layer(
    void*       map_ptr,
    const char* layer_id,
    const char* before_layer_id,
    MovinVertexProvider provider, void* user)
{
    if (!map_ptr || !layer_id || !provider) return -1;

#if defined(__ANDROID__)
    auto* nativeView = static_cast<mbgl::android::NativeMapView*>(map_ptr);
    auto& style = nativeView->getMap().getStyle();

    auto host = std::make_unique<ActiveLineHost>(provider, user);
    auto layer = std::make_unique<mbgl::style::CustomLayer>(
        std::string(layer_id), std::move(host));

    std::optional<std::string> before;
    if (before_layer_id && before_layer_id[0] != '\0') {
        before = std::string(before_layer_id);
    }
    style.addLayer(std::move(layer), before);
    return 0;
#else
    // iOS Metal stub — not yet implemented.
    (void)before_layer_id; (void)user;
    return -1;
#endif
}

extern "C"
__attribute__((visibility("default")))
int32_t movin_unregister_layer(void* map_ptr, const char* layer_id)
{
    if (!map_ptr || !layer_id) return -1;

#if defined(__ANDROID__)
    auto* nativeView = static_cast<mbgl::android::NativeMapView*>(map_ptr);
    auto& style = nativeView->getMap().getStyle();
    auto removed = style.removeLayer(std::string(layer_id));
    return removed ? 0 : -1;
#else
    return -1;
#endif
}

// ── GLES Shader for ActiveLineHost ──────────────────────────────────────────

#if defined(__ANDROID__)

#include <GLES2/gl2.h>

namespace {

const char* kVertSrc = R"(
    uniform mat4 u_matrix;
    attribute vec2 a_pos;
    void main() {
        gl_Position = u_matrix * vec4(a_pos, 0.0, 1.0);
    }
)";

const char* kFragSrc = R"(
    precision mediump float;
    uniform vec4 u_color;
    void main() {
        gl_FragColor = u_color;
    }
)";

unsigned int compile_shader(unsigned int type, const char* src) {
    unsigned int s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}

} // anonymous namespace

void ActiveLineHost::initialize() {
    auto vs = compile_shader(GL_VERTEX_SHADER, kVertSrc);
    auto fs = compile_shader(GL_FRAGMENT_SHADER, kFragSrc);
    program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    u_matrix = glGetUniformLocation(program, "u_matrix");
    u_color  = glGetUniformLocation(program, "u_color");
    a_pos    = glGetAttribLocation(program, "a_pos");
}

void ActiveLineHost::render(const mbgl::style::CustomLayerRenderParameters& params) {
    if (program == 0 || !provider) return;

    // Ask the Rust engine for the current Mercator vertex buffer.
    const float* xy = nullptr;
    int32_t pair_count = 0;
    int32_t ret = provider(provider_user, &xy, &pair_count);
    if (ret <= 0 || !xy || pair_count < 2) return;

    glUseProgram(program);

    // Set the projection matrix (Mercator world → clip space).
    float mat[16];
    for (int i = 0; i < 16; i++) mat[i] = static_cast<float>(params.projectionMatrix[i]);
    glUniformMatrix4fv(u_matrix, 1, GL_FALSE, mat);

    // Accent green line: #C8F751 with ~95% opacity (matching the Dart overlay).
    glUniform4f(u_color, 0.784f, 0.969f, 0.318f, 0.95f);

    // Upload vertex data and draw.
    glEnableVertexAttribArray(a_pos);
    glVertexAttribPointer(a_pos, 2, GL_FLOAT, GL_FALSE, 0, xy);
    glLineWidth(4.0f);
    glDrawArrays(GL_LINE_STRIP, 0, pair_count);

    // Casing (wider, darker line behind).
    // Draw casing first in a real impl; for simplicity we skip the z-fighting
    // casing pass in PR-4b — the custom layer is already an improvement over
    // the Dart overlay. Casing can be added in a follow-up.

    glDisableVertexAttribArray(a_pos);
}

void ActiveLineHost::deinitialize() {
    if (program) {
        glDeleteProgram(program);
        program = 0;
    }
}

#endif // __ANDROID__
