// RT Core (DXR 1.1 RayQuery) 邻域查询可行性测试
// 每个粒子作为一个 TLAS AABB 实例, compute shader 用 RayQuery 遍历 BVH 找邻居。
// 编译: cl /O2 /std:c++17 /EHsc dxr_probe.cpp /link d3d12.lib
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#include <cmath>
#include <cstring>
#include <chrono>

#pragma comment(lib, "d3d12.lib")

static ID3D12InfoQueue* g_iq = nullptr;
#define HR(x) do { HRESULT _hr=(x); if(FAILED(_hr)){ fprintf(stderr,"D3D12 hr=0x%08X at %s:%d\n",(unsigned)_hr,__FILE__,__LINE__); \
  if(g_iq) for(UINT64 _k=0;_k<g_iq->GetNumStoredMessages();++_k){ SIZE_T _sz=0; g_iq->GetMessage(_k,nullptr,&_sz); \
    std::vector<char> _b(_sz); g_iq->GetMessage(_k,(D3D12_MESSAGE*)_b.data(),&_sz); \
    fprintf(stderr,"  [D3D12] %s\n", ((D3D12_MESSAGE*)_b.data())->pDescription); } exit(1);} } while(0)
static double now_ms() { return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Particle { float x, y, z, pad; };
struct CBuf { uint32_t N; float Radius; uint32_t NumRays; uint32_t Pad; };

static ID3D12Resource* makeBuf(ID3D12Device* dev, UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
  D3D12_RESOURCE_DESC d{};
  d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
  d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  if (type == D3D12_HEAP_TYPE_DEFAULT) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
  ID3D12Resource* r = nullptr;
  HR(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r)));
  return r;
}

int main() {
  ID3D12Debug* dbg = nullptr;
  if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg)))) dbg->EnableDebugLayer();

  ID3D12Device* dev = nullptr;
  HR(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_1, IID_PPV_ARGS(&dev)));
  dev->QueryInterface(IID_PPV_ARGS(&g_iq));
  ID3D12Device5* dev5 = nullptr;
  HR(dev->QueryInterface(IID_PPV_ARGS(&dev5)));
  D3D12_FEATURE_DATA_D3D12_OPTIONS5 opt5{};
  HR(dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opt5, sizeof(opt5)));
  printf("=== DXR DEVICE ===\nRaytracingTier = %d (1=DXR1.0, 2=DXR1.1)\n", (int)opt5.RaytracingTier);
  if (opt5.RaytracingTier < D3D12_RAYTRACING_TIER_1_0) {
    printf("RT Core / DXR unavailable\n"); return 0;
  }

  // 读编译好的计算着色器
  FILE* f = fopen("dxr_query.cso", "rb");
  if (!f) { fprintf(stderr, "missing dxr_query.cso\n"); return 1; }
  fseek(f, 0, SEEK_END); long csSize = ftell(f); fseek(f, 0, SEEK_SET);
  std::vector<uint8_t> cs((size_t)csSize);
  if (fread(cs.data(), 1, csSize, f) != (size_t)csSize) return 1;
  fclose(f);

  D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  ID3D12CommandQueue* queue = nullptr;
  HR(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)));
  ID3D12CommandAllocator* alloc = nullptr;
  HR(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)));
  ID3D12GraphicsCommandList4* cmd = nullptr;
  HR(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&cmd)));
  HR(cmd->Close());
  ID3D12Fence* fence = nullptr;
  HR(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
  HANDLE ev = CreateEvent(nullptr, FALSE, FALSE, nullptr);
  UINT64 fenceVal = 0;
  auto submit = [&](ID3D12GraphicsCommandList4* cl) {
    HR(cl->Close());
    queue->ExecuteCommandLists(1, (ID3D12CommandList**)&cl);
    HR(queue->Signal(fence, ++fenceVal));
    HR(fence->SetEventOnCompletion(fenceVal, ev));
    WaitForSingleObject(ev, INFINITE);
  };

  // 根签名: table0 = SRV(t0=TLAS, t1=Particles), table1 = UAV(u0=OutCount), table2 = CBV(b0)
  D3D12_DESCRIPTOR_RANGE ranges[3]{};
  ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;  ranges[0].NumDescriptors = 2; ranges[0].BaseShaderRegister = 0;
  ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;  ranges[1].NumDescriptors = 1; ranges[1].BaseShaderRegister = 0;
  ranges[2].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;  ranges[2].NumDescriptors = 1; ranges[2].BaseShaderRegister = 0;
  D3D12_ROOT_PARAMETER rp[3]{};
  for (int i = 0; i < 3; ++i) {
    rp[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[i].DescriptorTable.NumDescriptorRanges = 1;
    rp[i].DescriptorTable.pDescriptorRanges = &ranges[i];
  }
  D3D12_ROOT_SIGNATURE_DESC rs{};
  rs.NumParameters = 3; rs.pParameters = rp;
  ID3DBlob* sig = nullptr, *sigErr = nullptr;
  HR(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &sigErr));
  ID3D12RootSignature* rootSig = nullptr;
  HR(dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSig)));

  D3D12_COMPUTE_PIPELINE_STATE_DESC psoDesc{};
  psoDesc.pRootSignature = rootSig;
  psoDesc.CS = { cs.data(), (SIZE_T)csSize };
  ID3D12PipelineState* pso = nullptr;
  HRESULT hps = dev->CreateComputePipelineState(&psoDesc, IID_PPV_ARGS(&pso));
    HR(hps);

  D3D12_DESCRIPTOR_HEAP_DESC dh{};
  dh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  dh.NumDescriptors = 4;
  dh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  ID3D12DescriptorHeap* heap = nullptr;
  HR(dev->CreateDescriptorHeap(&dh, IID_PPV_ARGS(&heap)));
  const UINT descInc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  auto hnd = [&](int i) { D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart(); h.ptr += i * descInc; return h; };
  auto gpuHnd = [&]() { return heap->GetGPUDescriptorHandleForHeapStart(); };

  // 单位四边形 (2 三角形) BLAS, 实例变换缩放/平移到每个粒子位置 (DXR 1.0)
  // 单位立方体 (8 顶点, 12 三角形), 任意方向射线均可求交
  const float verts[] = {
    -1,-1,-1,  1,-1,-1,  1, 1,-1, -1, 1,-1,
    -1,-1, 1,  1,-1, 1,  1, 1, 1, -1, 1, 1 };
  const uint32_t idxs[] = {
    0,1,2, 0,2,3,  4,6,5, 4,7,6,
    0,4,5, 0,5,1,  1,5,6, 1,6,2,
    2,6,7, 2,7,3,  3,7,4, 3,4,0 };
  ID3D12Resource* dVerts = makeBuf(dev, sizeof(verts), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
  ID3D12Resource* dIdxs = makeBuf(dev, sizeof(idxs), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
  void* p = nullptr;
  HR(dVerts->Map(0, nullptr, &p)); memcpy(p, verts, sizeof(verts)); dVerts->Unmap(0, nullptr);
  HR(dIdxs->Map(0, nullptr, &p)); memcpy(p, idxs, sizeof(idxs)); dIdxs->Unmap(0, nullptr);

  D3D12_RAYTRACING_GEOMETRY_DESC geo{};
  geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
  geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_NONE;   // 非不透明 -> RayQuery candidate 命中
  geo.Triangles.VertexBuffer.StartAddress = dVerts->GetGPUVirtualAddress();
  geo.Triangles.VertexBuffer.StrideInBytes = 12;
  geo.Triangles.VertexCount = 8;
  geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
  geo.Triangles.IndexBuffer = dIdxs->GetGPUVirtualAddress();
  geo.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
  geo.Triangles.IndexCount = 36;
  D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS blasIn{};
  blasIn.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
  blasIn.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
  blasIn.NumDescs = 1; blasIn.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
  blasIn.pGeometryDescs = &geo;
  D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO blasInfo{};
  dev5->GetRaytracingAccelerationStructurePrebuildInfo(&blasIn, &blasInfo);
  ID3D12Resource* dBlasScratch = makeBuf(dev, blasInfo.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
  ID3D12Resource* dBlas = makeBuf(dev, blasInfo.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);

  const uint32_t NUM_RAYS = 16;
  const float RADIUS = 0.045f;
  printf("\n=== DXR RayQuery neighbor query (rays=%u, radius=%.3f) ===\n", NUM_RAYS, RADIUS);
  const int ns[] = {1024, 4096, 16384};
  for (int n : ns) {
    std::vector<Particle> hP(n);
    for (int i = 0; i < n; ++i) {
      int gx = i % 128, gy = i / 128;
      hP[i] = {-1.f + gx * 0.016f, -1.f + gy * 0.016f, 0.f, 0.f};
    }
    ID3D12Resource* dP = makeBuf(dev, n * sizeof(Particle), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    HR(dP->Map(0, nullptr, &p)); memcpy(p, hP.data(), n * sizeof(Particle)); dP->Unmap(0, nullptr);

    ID3D12Resource* dInst = makeBuf(dev, n * sizeof(D3D12_RAYTRACING_INSTANCE_DESC), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    HR(dInst->Map(0, nullptr, &p));
    auto* inst = (D3D12_RAYTRACING_INSTANCE_DESC*)p;
    for (int i = 0; i < n; ++i) {
      memset(&inst[i], 0, sizeof(inst[i]));
      inst[i].Transform[0][0] = RADIUS; inst[i].Transform[1][1] = RADIUS; inst[i].Transform[2][2] = RADIUS;
      inst[i].Transform[0][3] = hP[i].x; inst[i].Transform[1][3] = hP[i].y; inst[i].Transform[2][3] = 0.f;
      inst[i].InstanceID = i;
      inst[i].InstanceMask = 1;
      inst[i].Flags = D3D12_RAYTRACING_INSTANCE_FLAG_NONE;
      inst[i].AccelerationStructure = dBlas->GetGPUVirtualAddress();
    }
    dInst->Unmap(0, nullptr);

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tlasIn{};
    tlasIn.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    tlasIn.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    tlasIn.NumDescs = n; tlasIn.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    tlasIn.InstanceDescs = dInst->GetGPUVirtualAddress();
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tlasInfo{};
    dev5->GetRaytracingAccelerationStructurePrebuildInfo(&tlasIn, &tlasInfo);
    ID3D12Resource* dTlasScratch = makeBuf(dev, tlasInfo.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource* dTlas = makeBuf(dev, tlasInfo.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
                                    D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);

    ID3D12Resource* dOut = makeBuf(dev, n * sizeof(uint32_t), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    ID3D12Resource* rOut = makeBuf(dev, n * sizeof(uint32_t), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource* dCb = makeBuf(dev, 256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    CBuf cb{(uint32_t)n, RADIUS, NUM_RAYS, 0};
    HR(dCb->Map(0, nullptr, &p)); memcpy(p, &cb, sizeof(cb)); dCb->Unmap(0, nullptr);

    D3D12_SHADER_RESOURCE_VIEW_DESC srvTlas{};
    srvTlas.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
    srvTlas.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvTlas.RaytracingAccelerationStructure.Location = dTlas->GetGPUVirtualAddress();
    dev->CreateShaderResourceView(nullptr, &srvTlas, hnd(1));
    D3D12_SHADER_RESOURCE_VIEW_DESC srvP{};
    srvP.Format = DXGI_FORMAT_UNKNOWN;
    srvP.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    srvP.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvP.Buffer.FirstElement = 0; srvP.Buffer.NumElements = n; srvP.Buffer.StructureByteStride = sizeof(Particle);
    dev->CreateShaderResourceView(dP, &srvP, hnd(0));
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    uav.Buffer.FirstElement = 0; uav.Buffer.NumElements = n; uav.Buffer.StructureByteStride = sizeof(uint32_t);
    dev->CreateUnorderedAccessView(dOut, nullptr, &uav, hnd(2));
    D3D12_CONSTANT_BUFFER_VIEW_DESC cbv{ dCb->GetGPUVirtualAddress(), 256 };
    dev->CreateConstantBufferView(&cbv, hnd(3));

    // A) 仅 AS 构建
    double t0 = now_ms();
    HR(cmd->Reset(alloc, nullptr));
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bDesc{};
    bDesc.Inputs = blasIn;
    bDesc.ScratchAccelerationStructureData = dBlasScratch->GetGPUVirtualAddress();
    bDesc.DestAccelerationStructureData = dBlas->GetGPUVirtualAddress();
    cmd->BuildRaytracingAccelerationStructure(&bDesc, 0, nullptr);
    D3D12_RESOURCE_BARRIER bar{};
    bar.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    bar.UAV.pResource = dBlasScratch;
    cmd->ResourceBarrier(1, &bar);
    bDesc.Inputs = tlasIn;
    bDesc.ScratchAccelerationStructureData = dTlasScratch->GetGPUVirtualAddress();
    bDesc.DestAccelerationStructureData = dTlas->GetGPUVirtualAddress();
    cmd->BuildRaytracingAccelerationStructure(&bDesc, 0, nullptr);
    submit(cmd);
    double tBuild = now_ms() - t0;

    // B) 仅 RayQuery dispatch
    t0 = now_ms();
    HR(alloc->Reset()); HR(cmd->Reset(alloc, pso));
    cmd->SetComputeRootSignature(rootSig);
    ID3D12DescriptorHeap* heaps[] = { heap };
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetComputeRootDescriptorTable(0, gpuHnd());
    D3D12_GPU_DESCRIPTOR_HANDLE h1 = gpuHnd(); h1.ptr += 2 * descInc;
    cmd->SetComputeRootDescriptorTable(1, h1);
    D3D12_GPU_DESCRIPTOR_HANDLE h3 = gpuHnd(); h3.ptr += 3 * descInc;
    cmd->SetComputeRootDescriptorTable(2, h3);
    cmd->Dispatch((n + 63) / 64, 1, 1);
    cmd->CopyResource(rOut, dOut);
    submit(cmd);
    double tDispatch = now_ms() - t0;

    D3D12_RANGE rr{0, (size_t)n * sizeof(uint32_t)};
    uint32_t* out = nullptr;
    HR(rOut->Map(0, &rr, (void**)&out));
    double avg = 0; uint32_t mx = 0;
    for (int i = 0; i < n; ++i) { avg += out[i]; mx = std::max(mx, out[i]); }
    rOut->Unmap(0, nullptr);
    // CPU 暴力精确邻居数 (用于校验 RayQuery 命中率)
    double exactAvg = 0;
    for (int i = 0; i < n; ++i) {
      int cnt = 0;
      for (int j = 0; j < n; ++j) if (i != j) {
        float dx = hP[i].x - hP[j].x, dy = hP[i].y - hP[j].y;
        if (dx*dx + dy*dy < (2*RADIUS)*(2*RADIUS)) ++cnt;
      }
      exactAvg += cnt;
    }
    printf("  N=%6d  TLAS_build=%7.3fms  RayQuery=%7.3fms  avgHits=%.1f (exact neighbors=%.1f) maxHits=%u\n",
           n, tBuild, tDispatch, avg / n, exactAvg / n, mx);

    dP->Release(); dInst->Release(); dTlasScratch->Release(); dTlas->Release();
    dOut->Release(); rOut->Release(); dCb->Release();
  }
  printf("\nNOTE: RayQuery 以有限射线近似邻域发现; 精确 kNN/半径查询需多次射线或 BVH 直接遍历。\n");
  return 0;
}
