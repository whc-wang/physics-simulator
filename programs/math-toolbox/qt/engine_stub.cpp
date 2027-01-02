// Desmos离线复刻版 · 无 CUDA 构建时的 GPU 引擎占位实现
#include "engine.h"

namespace mt {

std::unique_ptr<Engine> makeGpuEngine() { return nullptr; }

} // namespace mt
