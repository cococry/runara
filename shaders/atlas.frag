#version 450

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
layout(location = 2) flat in int v_layer;
layout(location = 3) flat in int v_kind;
layout(location = 5) flat in vec4 v_rect;
layout(location = 6) flat in float v_radius;
layout(set = 0, binding = 0) uniform sampler2DArray u_texture_array;
layout(location = 0) out vec4 out_color;

void main() {

  if (v_kind == 0) {
    out_color = v_color;
    return;
  }

  if (v_kind == 3) {
    /* mister round */
    vec2 q = abs(v_uv) - 0.5 * v_rect.zw + v_radius;
    float d = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0);
    float coverage = clamp(v_radius + 0.5 - d, 0.0, 1.0);
    out_color = vec4(v_color.rgb, v_color.a * coverage);
    return;
  }

  vec4 texel = texture(u_texture_array, vec3(v_uv, float(v_layer)));

  if (v_kind == 1)
    out_color = vec4(v_color.rgb, v_color.a * texel.a);
  else
    out_color = texel * v_color;
}
