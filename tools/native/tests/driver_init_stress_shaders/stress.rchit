#version 460
#extension GL_EXT_ray_tracing : require
layout(constant_id = 0) const uint SEED = 1u;
layout(location = 0) rayPayloadInEXT vec4 payload;
hitAttributeEXT vec2 bary;
void main() {
  vec3 b = vec3(1.0 - bary.x - bary.y, bary);
  vec4 c = vec4(b, gl_HitTEXT);
  for (uint i = 0u; i < 8u + (SEED & 7u); ++i) c = sin(c * 1.7 + float(i)) * cos(c.yzwx);
  payload = c;
}
