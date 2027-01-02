// DXR RayQuery 邻域探测着色器: 每个粒子向 NumRays 个方向发射短射线,
// 借助 RT Core 遍历 TLAS 中的粒子 AABB 实例, 统计命中的邻居数。
struct Particle { float3 p; float pad; };
RWStructuredBuffer<uint> OutCount;
StructuredBuffer<Particle> Particles;
RaytracingAccelerationStructure TLAS;
cbuffer Params { uint N; float Radius; uint NumRays; uint Pad; };

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
  uint i = tid.x;
  if (i >= N) return;
  float3 origin = Particles[i].p;
  uint found = 0;
  for (uint r = 0; r < NumRays; ++r) {
    float a = 6.2831853 * (float)r / (float)NumRays;
    float3 dir = normalize(float3(cos(a), sin(a), 0.0001));
    RayDesc ray;
    ray.Origin = origin + dir * (Radius * 1.05);   // 从自身 quad 外出发
    ray.TMin = 0.0;
    ray.TMax = 2.0 * Radius;
    ray.Direction = dir;
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(TLAS, RAY_FLAG_NONE, 0xff, ray);
    while (q.Proceed()) {
      if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
        uint id = q.CandidateInstanceID();
        if (id == i) continue;   // 跳过自身
        ++found;
        q.CommitNonOpaqueTriangleHit();
      }
    }
  }
  OutCount[i] = found;
}
