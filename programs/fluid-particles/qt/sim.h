#pragma once
#include <cstdint>
#include <cstdio>

// 流体力学（粒子模拟）· 2D 位置动力学流体 (PBF, Position Based Fluids)
// 物理坐标: 容器为 [kXMin,kXMax] x [kYMin,kYMax]; y 轴向上, 重力沿 -y。
namespace sim {

inline constexpr float kXMin = -1.0f, kXMax = 1.0f;
inline constexpr float kYMin = -0.75f, kYMax = 0.75f;
inline constexpr float kH = 0.034f;          // 光滑核半径 (支持域)
inline constexpr float kSpacing = 0.0145f;   // 静止晶格间距 (三角晶格)

struct Stats {
    int n = 0;                   // 粒子数
    float step_ms = 0.f;         // 最近一帧物理耗时 (毫秒)
    float max_speed = 0.f;       // 当前最大速率
    float avg_density_ratio = 1.f; // 平均密度 / 静止密度 (1 = 不可压)
    int bad = 0;                 // 非有限值或越界粒子数 (正常应为 0)
};

void init(int maxN);
void shutdown();
void clear();
int max_bodies();
long long engine_max_bodies();
int count();

// 追加粒子 (返回实际添加数); 坐标会被钳制在容器内
int add_body(float x, float y, float vx, float vy);
int add_bodies(const float* x, const float* y, const float* vx, const float* vy, int count);

// ---- 物理参数 ----
void set_gravity(float g);        // 重力加速度大小 (正=向下), 默认 9.8
float gravity();
void set_viscosity(float v);      // XSPH 黏性系数 0..0.5, 默认 0.08
float viscosity();
void set_restitution(float e);    // 壁面弹性系数 0..1 (0=贴壁停住, 1=完全弹性反弹), 默认 0.55
float restitution();
void set_iterations(int iters);   // PBF 约束迭代次数 1..8, 默认 3
int iterations();

// ---- 线程 ----
void set_threads(int threads);    // 1..1024
int threads();
void set_auto_threads(bool on);
bool auto_threads();
bool cpu_engine();

// 搅动: 对 (cx,cy) 半径 radius 内的粒子施加速度增量 (dvx,dvy), 随距离线性衰减
void apply_impulse(float cx, float cy, float dvx, float dvy, float radius);

// 推进一帧 (dt 秒; 内部 2 个子步)
void step(float dt);

// 把渲染数据 (x, y, speed) 交织写入 out (cap 个粒子, 每个 3 float); 返回写入粒子数
int fill_render(float* out, int cap);
// 复制全部粒子状态 (x,y,vx,vy) 供测试/基准使用; 返回粒子数
int copy_particles(float* out, int cap);

Stats stats();
float kinetic_energy();
void zero_momentum();

} // namespace sim
