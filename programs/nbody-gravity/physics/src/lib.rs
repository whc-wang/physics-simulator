// N 体引力沙盘 - 物理引擎 (编译目标: wasm32-unknown-unknown, no_std)
//
// 数据布局: 结构拆分数组 (SoA), 全部放在 WASM 线性内存的静态区,
// JS 侧通过导出的指针直接建立 Float32Array 视图读取, 零拷贝。
//
// 积分器: 半隐式欧拉 (辛积分), 配合软化因子 eps 避免近距奇点。
// 碰撞: 距离小于两半径之和时按动量守恒合并 (吸积)。

#![no_std]

use core::panic::PanicInfo;

// WASM 中 panic 用 unreachable trap 终止 (浏览器抛 RuntimeError), 而不是静默死循环挂起
#[panic_handler]
fn ph(_info: &PanicInfo) -> ! {
    core::arch::wasm32::unreachable()
}

const CAP: usize = 8192; // 最大天体数
const PREV_PTS: usize = 480; // 预览轨迹最大点数
const DIRECT_LIMIT: usize = 64; // 少于该数用精确 O(N²), 否则用 Barnes-Hut

// ---- Barnes-Hut 四叉树 (静态数组, 无堆分配, AoS 32 字节/节点对齐缓存行) ----
// 节点记录 (f32, 步长 8 = 32B):
//   [0]=质量  [1]=质心x  [2]=质心y  [3]=半宽  [4]=c0  [5..8]=子节点 c0..c3
// 子指针编码: 0=空; >0 = 内部子节点(实际索引 = 值-1); <0 = 占用叶, 叶首天体 = -(值+1)
// (TNEXT 链接叶内重合天体)。节点中心是冷数据, 分离到 NCX/NYC (仅插入阶段访问)。
// 插入顺序按 Morton(Z 序)排序 → 节点按空间相邻分配 → 遍历缓存命中率高。
const NODE_CAP: usize = 32768;
const MAX_DEPTH: u32 = 20;
const THETA2: f32 = 1.0; // theta = 1.0 (平方比较; 与 Qt 版一致)
const LIGHT_MASS: f32 = 2.0;   // 轻粒子阈值 (不合并, 气体行为)
const TSTRIDE: usize = 8;

#[repr(C)]
struct State {
    tn: usize,
    tree_overflow: bool,
    nt: [f32; NODE_CAP * TSTRIDE],
    ncx: [f32; NODE_CAP],
    nyc: [f32; NODE_CAP],
    tnext: [i32; CAP],
    tstack: [i32; NODE_CAP],
    skey: [u32; CAP],
    sord: [u32; CAP],
    sord2: [u32; CAP],
    rcnt: [u32; 256],
    n: usize,
    px: [f32; CAP],
    py: [f32; CAP],
    vx: [f32; CAP],
    vy: [f32; CAP],
    ms: [f32; CAP],
    axs: [f32; CAP],
    ays: [f32; CAP],
    pnc: usize,
    pb: [f32; PREV_PTS * 2],
    heavy: [u32; CAP],
}

impl State {
    const fn new() -> Self {
        Self {
            tn: 0, tree_overflow: false,
            nt: [0.0; NODE_CAP * TSTRIDE],
            ncx: [0.0; NODE_CAP], nyc: [0.0; NODE_CAP],
            tnext: [0; CAP], tstack: [0; NODE_CAP],
            skey: [0; CAP], sord: [0; CAP], sord2: [0; CAP], rcnt: [0; 256],
            n: 0,
            px: [0.0; CAP], py: [0.0; CAP], vx: [0.0; CAP], vy: [0.0; CAP],
            ms: [0.0; CAP], axs: [0.0; CAP], ays: [0.0; CAP],
            pnc: 0, pb: [0.0; PREV_PTS * 2], heavy: [0; CAP],
        }
    }
}

// 单线程 WASM: 唯一 unsafe 边界取得静态 State 的可变引用; 算法函数均为安全代码
static mut STATE: State = State::new();

#[inline(always)]
unsafe fn state() -> &'static mut State {
    unsafe { &mut *core::ptr::addr_of_mut!(STATE) }
}

// no_std 下没有 libm: 自己实现 sqrt (魔数法估初值 + 牛顿迭代) 与 cbrt
#[inline(always)]
fn sqrt(x: f32) -> f32 {
    if x <= 0.0 {
        return 0.0;
    }
    // 指数减半得到粗略初值
    let bits = (x.to_bits() >> 1) + 0x1FC0_0000;
    let mut r = f32::from_bits(bits);
    let mut k = 0;
    while k < 6 {
        r = 0.5 * (r + x / r);
        k += 1;
    }
    r
}

// 牛顿迭代 (r^3 = x), 初值取 x^(1/4)
#[inline(always)]
fn cbrt(x: f32) -> f32 {
    if x <= 0.0 {
        return 0.0;
    }
    let mut r = sqrt(sqrt(x));
    let mut k = 0;
    while k < 8 {
        r = (2.0 * r + x / (r * r)) / 3.0;
        k += 1;
    }
    r
}

// 半径 ∝ 质量^(1/3), JS 侧渲染用同样的公式。
// RMIN 与 Qt 版 BODY_RMIN 一致: 极小质量也保证可判定接触 (碰撞判据用同一公式)。
const RMIN: f32 = 1e-6;
#[inline(always)]
fn radius_of(m: f32) -> f32 {
    let r = 0.0032 * cbrt(m);
    if r < RMIN { RMIN } else { r }
}

#[no_mangle]
pub extern "C" fn count() -> u32 {
    unsafe { state().n as u32 }
}

#[no_mangle]
pub extern "C" fn px_ptr() -> *const f32 {
    unsafe { core::ptr::addr_of!(STATE.px) as *const f32 }
}

#[no_mangle]
pub extern "C" fn py_ptr() -> *const f32 {
    unsafe { core::ptr::addr_of!(STATE.py) as *const f32 }
}

#[no_mangle]
pub extern "C" fn vx_ptr() -> *const f32 {
    unsafe { core::ptr::addr_of!(STATE.vx) as *const f32 }
}

#[no_mangle]
pub extern "C" fn vy_ptr() -> *const f32 {
    unsafe { core::ptr::addr_of!(STATE.vy) as *const f32 }
}

#[no_mangle]
pub extern "C" fn ms_ptr() -> *const f32 {
    unsafe { core::ptr::addr_of!(STATE.ms) as *const f32 }
}

#[no_mangle]
pub extern "C" fn pb_ptr() -> *const f32 {
    unsafe { core::ptr::addr_of!(STATE.pb) as *const f32 }
}

#[no_mangle]
pub extern "C" fn add_body(x: f32, y: f32, vx: f32, vy: f32, m: f32) -> i32 {
    if !x.is_finite() || !y.is_finite() || !vx.is_finite() || !vy.is_finite()
        || !m.is_finite() || m <= 0.0 {
        return -1;
    }
    {
        let st = unsafe { state() };
        if st.n >= CAP {
            return -1;
        }
        let i = st.n;
        st.n += 1;
        st.px[i] = x;
        st.py[i] = y;
        st.vx[i] = vx;
        st.vy[i] = vy;
        st.ms[i] = m;   // 与 Qt 版 add_bodies 一致, 不做静默质量钳制
        i as i32
    }
}

#[no_mangle]
pub extern "C" fn clear_bodies() {
    {
        let st = unsafe { state() };
        st.n = 0;
    }
}

fn remove(st: &mut State, i: usize) {
    {
                let last = st.n - 1;
        if i != last {
            st.px[i] = st.px[last];
            st.py[i] = st.py[last];
            st.vx[i] = st.vx[last];
            st.vy[i] = st.vy[last];
            st.ms[i] = st.ms[last];
        }
        st.n = last;
    }
}

// 清除总动量 (整体平移), 让系统留在屏幕中央
#[no_mangle]
pub extern "C" fn zero_momentum() {
    {
        let st = unsafe { state() };
        let mut mx = 0.0;
        let mut my = 0.0;
        let mut mt = 0.0;
        let mut i = 0;
        while i < st.n {
            mx += st.vx[i] * st.ms[i];
            my += st.vy[i] * st.ms[i];
            mt += st.ms[i];
            i += 1;
        }
        if mt <= 0.0 {
            return;
        }
        mx /= mt;
        my /= mt;
        i = 0;
        while i < st.n {
            st.vx[i] -= mx;
            st.vy[i] -= my;
            i += 1;
        }
    }
}

// 删除飞出边界的天体, 防止数量无限膨胀
#[no_mangle]
pub extern "C" fn remove_outside(bound: f32) {
    if !bound.is_finite() || bound <= 0.0 {
        return;
    }
    {
        let st = unsafe { state() };
        let mut i = 0;
        while i < st.n {
            if st.px[i].abs() > bound || st.py[i].abs() > bound {
                remove(st, i);
            } else {
                i += 1;
            }
        }
    }
}

// ---- Barnes-Hut 四叉树 ----

#[inline(always)]
fn quadrant(st: &State, node: usize, x: f32, y: f32) -> usize {
    // bit0 = x 半平面, bit1 = y 半平面 (中心在冷数组 NCX/NYC)
    (((x > st.ncx[node]) as usize) | (((y > st.nyc[node]) as usize) << 1)) as usize
}

// 在 node 的 q 象限创建子节点, 返回其索引
#[inline(always)]
fn make_child(st: &mut State, node: usize, q: usize) -> usize {
    // 容量护栏: 任何调用路径 (分裂/内部下降) 都不得越过 NODE_CAP 写 NT/NCX/NYC。
    // 返回 usize::MAX 表示树满; build_tree 置 TREE_OVERFLOW, step 改走精确直和。
    if st.tn >= NODE_CAP {
        st.tree_overflow = true;
        return usize::MAX;
    }
    let b = node * TSTRIDE;
    let nn = st.tn;
    st.tn += 1;
    st.nt[b + 4 + q] = (nn + 1) as f32;   // 内部子节点编码: 索引+1
    let c = nn * TSTRIDE;
    // 关键: 新节点全部字段清零, 否则会复用上一帧树的陈旧索引导致死循环
    for k in 0..TSTRIDE { st.nt[c + k] = 0.0; }
    let hs = st.nt[b + 3] * 0.5;
    st.nt[c + 3] = hs;
    st.ncx[nn] = st.ncx[node] + if q & 1 == 1 { hs } else { -hs };
    st.nyc[nn] = st.nyc[node] + if q & 2 == 2 { hs } else { -hs };
    nn
}

// Morton (Z 序) 编码: 两个 16bit 坐标交织成 32bit
#[inline(always)]
fn part1by1(mut x: u32) -> u32 {
    x &= 0xFFFF;
    x = (x | (x << 8)) & 0x00FF_00FF;
    x = (x | (x << 4)) & 0x0F0F_0F0F;
    x = (x | (x << 2)) & 0x3333_3333;
    x = (x | (x << 1)) & 0x5555_5555;
    x
}

// 按 Morton 码对天体索引做 LSD 基数排序 (4 趟 × 8bit, O(N))
fn morton_sort(st: &mut State, n: usize) {
    let mut xmin = st.px[0];
    let mut xmax = st.px[0];
    let mut ymin = st.py[0];
    let mut ymax = st.py[0];
    let mut i = 0;
    while i < n {
        if st.px[i] < xmin { xmin = st.px[i]; }
        if st.px[i] > xmax { xmax = st.px[i]; }
        if st.py[i] < ymin { ymin = st.py[i]; }
        if st.py[i] > ymax { ymax = st.py[i]; }
        i += 1;
    }
    let sx = (xmax - xmin).max(1e-6);
    let sy = (ymax - ymin).max(1e-6);
    i = 0;
    while i < n {
        let u = (((st.px[i] - xmin) / sx) * 65535.0).min(65535.0) as u32;
        let v = (((st.py[i] - ymin) / sy) * 65535.0).min(65535.0) as u32;
        st.skey[i] = part1by1(u) | (part1by1(v) << 1);
        st.sord[i] = i as u32;
        i += 1;
    }
    // LSD 基数排序: 4 趟 × 8bit (SORD → SORD2 → SORD → ... 偶数趟后结果在 SORD)
    let mut from_a = true;
    let mut pass = 0;
    while pass < 4 {
        let shift = pass * 8;
        // 通过 State 字段切片访问, 全部为安全代码
        let mut c = 0usize;
        while c < 256 { st.rcnt[c] = 0; c += 1; }
        let mut i = 0;
        while i < n {
            let idx = if from_a { st.sord[i] } else { st.sord2[i] };
            let d = ((st.skey[idx as usize] >> shift) & 0xFF) as usize;
            st.rcnt[d] += 1;
            i += 1;
        }
        let mut sum = 0u32;
        i = 0;
        while i < 256 {
            let c = st.rcnt[i];
            st.rcnt[i] = sum;
            sum += c;
            i += 1;
        }
        i = 0;
        while i < n {
            let idx = if from_a { st.sord[i] } else { st.sord2[i] };
            let d = ((st.skey[idx as usize] >> shift) & 0xFF) as usize;
            if from_a { st.sord2[st.rcnt[d] as usize] = idx; } else { st.sord[st.rcnt[d] as usize] = idx; }
            st.rcnt[d] += 1;
            i += 1;
        }
        from_a = !from_a;
        pass += 1;
    }
    // 4 趟偶数后结果在 SORD
}

// 插入一个天体 (沿途累计质量与质心和)
fn insert_body(st: &mut State, i: usize) {
    if st.tree_overflow { return; }
    let mi = st.ms[i];
    let xi = st.px[i];
    let yi = st.py[i];
    let mut node = 0usize;
    let mut depth = 0u32;
    loop {
        let b = node * TSTRIDE;
        let c0 = st.nt[b + 4] as i32;
        if c0 == 0 && st.nt[b] == 0.0 {
            // 空叶: 累计并放入 (编码: c0 = -(i+1))
            st.nt[b] = mi;
            st.nt[b + 1] = xi * mi;
            st.nt[b + 2] = yi * mi;
            st.nt[b + 4] = -(i as f32 + 1.0);
            st.tnext[i] = -1;
            return;
        }
        // 累计质量与质心和 (内部节点 / 占用叶)
        st.nt[b] += mi;
        st.nt[b + 1] += xi * mi;
        st.nt[b + 2] += yi * mi;
        if c0 < 0 {
            // 占用叶
            if depth >= MAX_DEPTH || st.tn >= NODE_CAP - 4 {
                // 深度/容量上限: 链到旧链首
                st.tnext[i] = -c0 - 1;
                st.nt[b + 4] = -(i as f32 + 1.0);
                return;
            }
            // 分裂: 把旧链下推到子节点
            st.nt[b + 4] = 0.0;
            let mut j = -c0 - 1;
            while j != -1 {
                let ju = j as usize;
                let nj = st.tnext[ju];
                st.tnext[ju] = -1;
                let qj = quadrant(st, node, st.px[ju], st.py[ju]);
                // 同一象限可能有多个旧天体: 复用已创建的子节点并累加质量/质心/链,
                // 否则 make_child 会覆盖父槽位, 使先前子节点成为孤儿 (父质量仍计入但遍历不可达)。
                let slot = b + 4 + qj;
                let old_child = st.nt[slot] as i32;
                let cj = if old_child == 0 { make_child(st, node, qj) } else { (old_child - 1) as usize };
                if cj == usize::MAX { return; }
                let cb = cj * TSTRIDE;
                let cur_head = st.nt[cb + 4] as i32;
                if cur_head == 0 {
                    st.nt[cb] = st.ms[ju];
                    st.nt[cb + 1] = st.px[ju] * st.ms[ju];
                    st.nt[cb + 2] = st.py[ju] * st.ms[ju];
                    st.nt[cb + 4] = -(j as f32 + 1.0);
                } else {
                    // 子节点已是占用叶: 把 j 压入叶链并累计质量/质心
                    st.tnext[ju] = -cur_head - 1;
                    st.nt[cb] += st.ms[ju];
                    st.nt[cb + 1] += st.px[ju] * st.ms[ju];
                    st.nt[cb + 2] += st.py[ju] * st.ms[ju];
                    st.nt[cb + 4] = -(j as f32 + 1.0);
                }
                j = nj;
            }
            // 继续 loop: i 沿内部节点路径下降 (空叶分支会累计 i 到子节点)
            let q = quadrant(st, node, xi, yi);
            let cc = st.nt[b + 4 + q] as i32;
            node = if cc == 0 {
                let c = make_child(st, node, q);
                if c == usize::MAX { return; }
                c
            } else { (cc - 1) as usize };
            depth += 1;
        } else {
            // 内部节点: 下降 (容量由 make_child 内部统一检查)
            let q = quadrant(st, node, xi, yi);
            let cc = st.nt[b + 4 + q] as i32;
            node = if cc == 0 {
                let c = make_child(st, node, q);
                if c == usize::MAX { return; }
                c
            } else { (cc - 1) as usize };
            depth += 1;
        }
    }
}

// 构建四叉树并把节点质心归一化
fn build_tree(st: &mut State) {
    let n = st.n;
    // 包围盒
    let mut xmin = st.px[0];
    let mut xmax = st.px[0];
    let mut ymin = st.py[0];
    let mut ymax = st.py[0];
    let mut i = 1;
    while i < n {
        if st.px[i] < xmin { xmin = st.px[i]; }
        if st.px[i] > xmax { xmax = st.px[i]; }
        if st.py[i] < ymin { ymin = st.py[i]; }
        if st.py[i] > ymax { ymax = st.py[i]; }
        i += 1;
    }
    st.tn = 1;
    st.tree_overflow = false;
    for k in 0..TSTRIDE { st.nt[k] = 0.0; }
    st.ncx[0] = (xmin + xmax) * 0.5;
    st.nyc[0] = (ymin + ymax) * 0.5;
    st.nt[3] = (xmax - xmin).max(ymax - ymin) * 0.55 + 0.01;
    // Morton 排序后按 Z 序插入 (空间相邻的天体 → 节点分配相邻)
    morton_sort(st, n);
    i = 0;
    while i < n && !st.tree_overflow {
        insert_body(st, st.sord[i] as usize);
        i += 1;
    }
    if st.tree_overflow { return; }   // 树满: 不归一化残缺树, step 改走直和
    // 质心归一化 (热循环里省去除法)
    i = 0;
    while i < st.tn {
        let b = i * TSTRIDE;
        let m = st.nt[b];
        if m > 0.0 {
            st.nt[b + 1] /= m;
            st.nt[b + 2] /= m;
        }
        i += 1;
    }
}

// BH 遍历计算天体 i 的加速度
fn accel_bh(st: &mut State, i: usize, g: f32, e2: f32) -> (f32, f32) {
    let xi = st.px[i];
    let yi = st.py[i];
    st.tstack[0] = 0;
    let mut sp = 1usize;
    let mut ax = 0.0;
    let mut ay = 0.0;
    while sp > 0 {
        sp -= 1;
        let node = st.tstack[sp] as usize;
        let b = node * TSTRIDE;
        let m = st.nt[b];
        if m <= 0.0 { continue; }
        let c0 = st.nt[b + 4] as i32;
        if c0 < 0 {
            // 占用叶: 直接对链中天体求对 (跳过自身)
            let mut j = -c0 - 1;
            while j != -1 {
                let ju = j as usize;
                if ju != i {
                    let dx = st.px[ju] - xi;
                    let dy = st.py[ju] - yi;
                    let d2 = dx * dx + dy * dy + e2;
                    let w = g * st.ms[ju] / (d2 * sqrt(d2));
                    ax += dx * w;
                    ay += dy * w;
                }
                j = st.tnext[ju];
            }
        } else {
            let dx = st.nt[b + 1] - xi;
            let dy = st.nt[b + 2] - yi;
            let d2 = dx * dx + dy * dy + e2;
            // BH 判据: (节点边长)² < theta² * d² → 远节点整团近似
            let s = st.nt[b + 3] * 2.0;
            if s * s < THETA2 * d2 {
                let w = g * m / (d2 * sqrt(d2));
                ax += dx * w;
                ay += dy * w;
            } else {
                let mut k = 0;
                while k < 4 {
                    let c = st.nt[b + 4 + k] as i32;
                    if c > 0 {
                        st.tstack[sp] = c - 1;
                        sp += 1;
                    }
                    k += 1;
                }
            }
        }
    }
    (ax, ay)
}

// 碰撞合并扫描: 距离小于两半径之和时按动量守恒吸积。
// 只有重天体 (质量 >= LIGHT_MASS) 参与合并 → 先收集重天体索引再两两检查,
// 纯轻粒子场景 (星云) 直接跳过, 避免 O(N²) 扫描拖垮大量粒子时的帧率。
fn collide(st: &mut State) {
    {
                // 收集重天体索引
        let mut hn = 0usize;
        let mut i = 0;
        while i < st.n {
            if st.ms[i] >= LIGHT_MASS {
                st.heavy[hn] = i as u32;
                hn += 1;
            }
            i += 1;
        }
        if hn < 2 {
            return;
        }
        let mut guard = 0;
        'scan: while guard < 64 {
            guard += 1;
            // 每轮重收集 (合并后索引会变)
            let mut hn2 = 0usize;
            i = 0;
            while i < st.n {
                if st.ms[i] >= LIGHT_MASS {
                    st.heavy[hn2] = i as u32;
                    hn2 += 1;
                }
                i += 1;
            }
            if hn2 < 2 {
                return;
            }
            let mut a = 0;
            while a < hn2 {
                let ia = st.heavy[a] as usize;
                let mut b = a + 1;
                while b < hn2 {
                    let ib = st.heavy[b] as usize;
                    let dx = st.px[ib] - st.px[ia];
                    let dy = st.py[ib] - st.py[ia];
                    let rr = radius_of(st.ms[ia]) + radius_of(st.ms[ib]);
                    if dx * dx + dy * dy < rr * rr {
                        let m = st.ms[ia] + st.ms[ib];
                        st.px[ia] = (st.px[ia] * st.ms[ia] + st.px[ib] * st.ms[ib]) / m;
                        st.py[ia] = (st.py[ia] * st.ms[ia] + st.py[ib] * st.ms[ib]) / m;
                        st.vx[ia] = (st.vx[ia] * st.ms[ia] + st.vx[ib] * st.ms[ib]) / m;
                        st.vy[ia] = (st.vy[ia] * st.ms[ia] + st.vy[ib] * st.ms[ib]) / m;
                        st.ms[ia] = m;
                        remove(st, ib);
                        continue 'scan;
                    }
                    b += 1;
                }
                a += 1;
            }
            break;
        }
    }
}

// 推进一步 (半隐式欧拉), 步进前后各做一次碰撞合并
#[no_mangle]
pub extern "C" fn step(dt: f32, g: f32, eps: f32) {
    if !dt.is_finite() || dt <= 0.0 || !g.is_finite() || g < 0.0
        || !eps.is_finite() || eps <= 0.0 {
        return;
    }
    {
        let st = unsafe { state() };
        collide(st, );
        let n = st.n;
        if n == 0 {
            return;
        }
        let e2 = eps * eps;
        let mut i: usize = 0;

        if n <= DIRECT_LIMIT {
            // 精确 O(N²): 少量天体时最准确也最快
            while i < n {
                let mut ax = 0.0;
                let mut ay = 0.0;
                let xi = st.px[i];
                let yi = st.py[i];
                let mut j = 0;
                while j < n {
                    if j != i {
                        let dx = st.px[j] - xi;
                        let dy = st.py[j] - yi;
                        let d2 = dx * dx + dy * dy + e2;
                        // a = G*Mj * d / |d|^3 = G*Mj * d / (d2 * sqrt(d2))
                        let w = g * st.ms[j] / (d2 * sqrt(d2));
                        ax += dx * w;
                        ay += dy * w;
                    }
                    j += 1;
                }
                st.axs[i] = ax;
                st.ays[i] = ay;
                i += 1;
            }
        } else {
            // Barnes-Hut O(N log N): 大量粒子时使用
            build_tree(st, );
            if st.tree_overflow {
                // 节点数组满 (极端聚类/棋盘分布): 回退精确 O(N²), 保证不越界且物理正确
                while i < n {
                    let mut ax = 0.0;
                    let mut ay = 0.0;
                    let xi = st.px[i];
                    let yi = st.py[i];
                    let mut j = 0;
                    while j < n {
                        if j != i {
                            let dx = st.px[j] - xi;
                            let dy = st.py[j] - yi;
                            let d2 = dx * dx + dy * dy + e2;
                            let w = g * st.ms[j] / (d2 * sqrt(d2));
                            ax += dx * w;
                            ay += dy * w;
                        }
                        j += 1;
                    }
                    st.axs[i] = ax;
                    st.ays[i] = ay;
                    i += 1;
                }
            } else {
                while i < n {
                    let (ax, ay) = accel_bh(st, i, g, e2);
                    st.axs[i] = ax;
                    st.ays[i] = ay;
                    i += 1;
                }
            }
        }

        i = 0;
        while i < n {
            st.vx[i] += st.axs[i] * dt;
            st.vy[i] += st.ays[i] * dt;
            st.px[i] += st.vx[i] * dt;
            st.py[i] += st.vy[i] * dt;
            i += 1;
        }

        collide(st, );
    }
}

// 发射前的轨迹预览: 把候选质点对着当前所有天体做前向积分 (其余天体视为静止近似)
// 结果写入 PB 缓冲, 返回点数
#[no_mangle]
pub extern "C" fn preview(
    x0: f32,
    y0: f32,
    vx0: f32,
    vy0: f32,
    _m: f32,
    dt: f32,
    steps: u32,
    g: f32,
    eps: f32,
) -> u32 {
    if !x0.is_finite() || !y0.is_finite() || !vx0.is_finite() || !vy0.is_finite()
        || !dt.is_finite() || dt <= 0.0 || !g.is_finite() || g < 0.0
        || !eps.is_finite() || eps <= 0.0 {
        return 0;
    }
    {
        let st = unsafe { state() };
        let n = st.n;
        st.pnc = 0;
        if n == 0 {
            return 0;
        }
        // 与实际 step() 使用同一软化长度 (此前硬编码 0.03 导致八字/星云预览偏离)
        let e2 = eps * eps;
        let mut x = x0;
        let mut y = y0;
        let mut vx = vx0;
        let mut vy = vy0;
        st.pb[0] = x;
        st.pb[1] = y;
        st.pnc = 1;
        let mut s = 0;
        while s < steps && st.pnc < PREV_PTS {
            let mut ax = 0.0;
            let mut ay = 0.0;
            let mut j = 0;
            while j < n {
                let dx = st.px[j] - x;
                let dy = st.py[j] - y;
                let d2 = dx * dx + dy * dy + e2;
                let w = g * st.ms[j] / (d2 * sqrt(d2));
                ax += dx * w;
                ay += dy * w;
                j += 1;
            }
            vx += ax * dt;
            vy += ay * dt;
            x += vx * dt;
            y += vy * dt;
            st.pb[2 * st.pnc] = x;
            st.pb[2 * st.pnc + 1] = y;
            st.pnc += 1;
            s += 1;
        }
        st.pnc as u32
    }
}
