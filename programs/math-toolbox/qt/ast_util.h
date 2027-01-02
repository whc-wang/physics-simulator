#pragma once
// Desmos离线复刻版 · AST 变换 (函数定义展开、with 代换、方程改写)
#include "latex.h"
#include <map>
#include <string>

namespace mt {

// 深拷贝节点 (共享子树直接复制)
NodePtr cloneNode(const NodePtr& n);

// 将 n 中所有自由变量 var 替换为 val (不进入绑定该变量的积分/求和)
NodePtr substitute(const NodePtr& n, const std::string& var, const NodePtr& val);

// 展开用户函数定义 (f(x)=...) 与 with 代换
NodePtr expandDefs(const NodePtr& n, const std::map<std::string, NodePtr>& funcs, int depth = 0);

// 方程 lhs=rhs -> lhs-rhs (隐函数 F(x,y)=0)
NodePtr eqToZero(const NodePtr& eq);

// 节点 -> 可读纯文本 (用于调试/结果)
std::string nodeToText(const NodePtr& n);

} // namespace mt
