#ifndef RECOMP_BUMP2D_H
#define RECOMP_BUMP2D_H
/* Native two-dimensional dependent sampling. Displacement is already decoded
 * into signed float components by the caller; no source GPU formats or register
 * encodings belong here. Each axis maps one displacement component into UV.
 * The optional gain modulates all four sampled color components without clamping.
 * Sampling, address/filter policy and ownership remain with the renderer.
 * CPU evaluation requires ordered float32 arithmetic. GPU denormal behavior is
 * backend-defined; exact CPU/GPU comparisons require normal intermediate values.
 */
#include <math.h>
#include <stddef.h>

typedef struct RecompBump2D {
    float from_u[2];
    float from_v[2];
    float luminance_scale;
    float luminance_offset;
} RecompBump2D;

static inline int recomp_bump2d_valid(const RecompBump2D *parameters, int luminance) {
    if (!parameters || (luminance != 0 && luminance != 1)) return 0;
    for (unsigned i = 0; i < 2; ++i)
        if (!isfinite(parameters->from_u[i]) || !isfinite(parameters->from_v[i])) return 0;
    return !luminance || (isfinite(parameters->luminance_scale) &&
                          isfinite(parameters->luminance_offset));
}

/* All output writes occur after validation, permitting input/output aliases.
 * Invalid/nonfinite input or overflow leaves the caller's output unchanged.
 * Unused luminance data does not participate in validation or arithmetic.
 */
static inline int recomp_bump2d_apply(const RecompBump2D *parameters,
    const float uv[2], const float displacement[2], float luminance_value,
    int luminance, float output[3]) {
    if (!uv || !displacement || !output || !recomp_bump2d_valid(parameters, luminance) ||
        !isfinite(uv[0]) || !isfinite(uv[1]) || !isfinite(displacement[0]) ||
        !isfinite(displacement[1]) || (luminance && !isfinite(luminance_value))) return 0;
    float ux = parameters->from_u[0] * displacement[0];
    float uy = parameters->from_u[1] * displacement[0];
    float vx = parameters->from_v[0] * displacement[1];
    float vy = parameters->from_v[1] * displacement[1];
    float dx = ux + vx;
    float dy = uy + vy;
    float next[3] = {uv[0] + dx, uv[1] + dy, 1.0f};
    if (luminance) {
        float scaled = parameters->luminance_scale * luminance_value;
        next[2] = scaled + parameters->luminance_offset;
    }
    for (unsigned i = 0; i < 3; ++i) if (!isfinite(next[i])) return 0;
    for (unsigned i = 0; i < 3; ++i) output[i] = next[i];
    return 1;
}

/* Embed this source once in a shader. The caller supplies decoded displacement,
 * packed axes {from_u.xy, from_v.xy}, and {scale,offset}. HLSL retains operation
 * ordering using precise intermediates. GLSL syntax is provided for the shared
 * renderer; its backend numerical/device validation remains separate.
 */
static inline const char *recomp_bump2d_shader(int glsl) {
    static const char hlsl[] =
        "float3 recomp_bump2d_eval(float2 uv,float2 d,float4 axis,float2 light,float l,bool enabled){\n"
        "precise float2 u=axis.xy*d.x;precise float2 v=axis.zw*d.y;\n"
        "precise float2 delta=u+v;precise float2 mapped=uv+delta;\n"
        "precise float scaled=light.x*l;precise float gain=scaled+light.y;\n"
        "return float3(mapped,enabled?gain:1.0);}\n";
    static const char glsl_source[] =
        "vec3 recomp_bump2d_eval(vec2 uv,vec2 d,vec4 axis,vec2 light,float l,bool enabled){\n"
        "vec2 u=axis.xy*d.x;vec2 v=axis.zw*d.y;vec2 delta=u+v;vec2 mapped=uv+delta;\n"
        "float scaled=light.x*l;float gain=scaled+light.y;return vec3(mapped,enabled?gain:1.0);}\n";
    return glsl == 0 ? hlsl : glsl == 1 ? glsl_source : NULL;
}
#endif
