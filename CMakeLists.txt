cmake_minimum_required(VERSION 3.21)
project(physics-simulator VERSION 1.0.0 LANGUAGES CXX)

# 跨平台构建脚本 (重点支持 Windows + MSVC; Linux 仍可用各目录的 build.sh)。
# 产物布局与 build.sh 保持一致, 以便主入口按仓库布局找到子程序:
#   <root>/physics-simulator(.exe)
#   programs/nbody-gravity/qt/nbody-gravity(.exe) / nbody-gravity-cpu(.exe)
#   programs/micro-particles/qt/micro-particles(.exe) / micro-particles-cpu(.exe)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "构建类型" FORCE)
endif()

option(PS_BUILD_GPU "构建 CUDA GPU 引擎 (需要 CUDA Toolkit)" ON)
option(PS_BUILD_CPU "构建 CPU 引擎 (AVX2 + OpenMP)" ON)
option(PS_FETCH_ZLIB "未找到 zlib 时自动下载源码构建 (需要网络)" ON)
option(PS_ENABLE_ASAN "开启 AddressSanitizer (MSVC /fsanitize=address, GCC/Clang -fsanitize=address)" OFF)
option(PS_ENABLE_UBSAN "开启 UndefinedBehaviorSanitizer (仅 GCC/Clang)" OFF)
option(PS_USE_RUST_LATEX "使用安全 Rust (cxx FFI) 实现数学工具箱 LaTeX 预处理" ON)

# ---------------- 依赖: Qt5 Widgets ----------------
find_package(Qt5 5.12 COMPONENTS Widgets REQUIRED)

# ---------------- 依赖: OpenGL ----------------
find_package(OpenGL REQUIRED)

# ---------------- 依赖: zlib (插件 ZIP 解包用) ----------------
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
    if(TARGET ZLIB::ZLIB)
        set(PS_ZLIB_TARGET ZLIB::ZLIB)
    else()
        set(PS_ZLIB_TARGET ${ZLIB_LIBRARIES})
    endif()
    message(STATUS "zlib: ${PS_ZLIB_TARGET}")
elseif(PS_FETCH_ZLIB)
    message(STATUS "zlib 未找到, 通过 FetchContent 下载 zlib 1.3.1 ...")
    include(FetchContent)
    set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
    # zlib 1.3.1 的 CMakeLists 最低版本较旧, CMake 4.x 需要放行策略下限
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.0)
        set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
    endif()
    FetchContent_Declare(zlib
        URL https://zlib.net/fossils/zlib-1.3.1.tar.gz
        URL_HASH SHA256=9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(zlib)
    if(TARGET zlibstatic)
        set(PS_ZLIB_TARGET zlibstatic)
    elseif(TARGET zlib)
        set(PS_ZLIB_TARGET zlib)
    else()
        message(FATAL_ERROR "zlib FetchContent 未生成可用目标")
    endif()
    message(STATUS "zlib: ${PS_ZLIB_TARGET} (FetchContent)")
else()
    message(FATAL_ERROR "未找到 zlib。请安装 zlib 并设置 ZLIB_ROOT, 或保持 -DPS_FETCH_ZLIB=ON")
endif()

# ---------------- CUDA (可选) ----------------
set(PS_HAVE_CUDA FALSE)
if(PS_BUILD_GPU)
    include(CheckLanguage)
    check_language(CUDA)
    if(CMAKE_CUDA_COMPILER)
        if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
            # 默认 sm_86 (Ampere); 可用 -DCMAKE_CUDA_ARCHITECTURES=89 等覆盖
            set(CMAKE_CUDA_ARCHITECTURES 86 CACHE STRING "CUDA GPU 架构 (如 86 / 89 / 90)")
        endif()
        enable_language(CUDA)
        set(PS_HAVE_CUDA TRUE)
        if(NOT DEFINED CMAKE_CUDA_STANDARD)
            set(CMAKE_CUDA_STANDARD 17)
            set(CMAKE_CUDA_STANDARD_REQUIRED ON)
        endif()
        message(STATUS "CUDA: ${CMAKE_CUDA_COMPILER} (arch=${CMAKE_CUDA_ARCHITECTURES})")
    else()
        message(WARNING "未找到 CUDA 编译器 (nvcc), 跳过 GPU 引擎; 可设置 -DCMAKE_CUDA_COMPILER=<nvcc 路径>")
    endif()
endif()

# ---------------- 公共编译选项 ----------------
function(ps_common_target_options tgt)
    target_include_directories(${tgt} PRIVATE "${CMAKE_SOURCE_DIR}/common")
    if(MSVC)
        target_compile_definitions(${tgt} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
        target_compile_options(${tgt} PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
            $<$<COMPILE_LANGUAGE:CXX>:/W3>
            $<$<COMPILE_LANGUAGE:CXX>:/MP>
            $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>
            $<$<COMPILE_LANGUAGE:CXX>:/bigobj>
            $<$<COMPILE_LANGUAGE:CXX>:/GS>
            $<$<COMPILE_LANGUAGE:CXX>:/sdl>
            $<$<COMPILE_LANGUAGE:CXX>:$<$<CONFIG:Debug>:/RTC1>>)
        # nvcc 调用的主机编译器同样需要 UTF-8 源码解释 (/utf-8);
        # CUDA 13+ 的 CCCL 头文件要求 MSVC 标准预处理器 (/Zc:preprocessor)
        target_compile_options(${tgt} PRIVATE
            $<$<COMPILE_LANGUAGE:CUDA>:-O3>
            $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/utf-8>
            $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/Zc:preprocessor>
            $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/bigobj>
            $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/GS>)
        if(PS_ENABLE_ASAN)
            target_compile_options(${tgt} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/fsanitize=address /Zi>)
            target_link_options(${tgt} PRIVATE /DEBUG)
        endif()
    else()
        target_compile_options(${tgt} PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-O2 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wformat=2 -Wformat-security>
            $<$<COMPILE_LANGUAGE:CUDA>:-O3>)
        if(PS_ENABLE_ASAN)
            target_compile_options(${tgt} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fsanitize=address -fno-omit-frame-pointer>)
            target_link_options(${tgt} PRIVATE -fsanitize=address)
        endif()
        if(PS_ENABLE_UBSAN)
            target_compile_options(${tgt} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fsanitize=undefined -fno-sanitize-recover=all>)
            target_link_options(${tgt} PRIVATE -fsanitize=undefined)
        endif()
    endif()
endfunction()

# 输出目录与 build.sh 的仓库布局一致 (多配置生成器也要落到同一目录)
function(ps_output_dir tgt dir)
    set_target_properties(${tgt} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${dir}")
    foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set_target_properties(${tgt} PROPERTIES RUNTIME_OUTPUT_DIRECTORY_${cfg} "${dir}")
    endforeach()
endfunction()

# Windows: 以 GUI 子系统链接 (默认不弹出终端窗口); 入口仍使用标准 main()
# (带 --debug 启动时由程序自行 AttachConsole/AllocConsole 显示终端)
function(ps_windows_gui tgt)
    if(WIN32)
        set_target_properties(${tgt} PROPERTIES WIN32_EXECUTABLE TRUE)
        if(MSVC)
            target_link_options(${tgt} PRIVATE "/ENTRY:mainCRTStartup")
        endif()
    endif()
endfunction()

function(ps_use_cuda tgt)
    if(MSVC)
        set_target_properties(${tgt} PROPERTIES CUDA_RUNTIME_LIBRARY Static)
    endif()
endfunction()

set(PS_QT_LIBS Qt5::Widgets OpenGL::GL)
if(WIN32)
    # ps_common 的 Windows 目录 ACL 信任校验使用 advapi32
    list(APPEND PS_QT_LIBS advapi32)
endif()

# ---------------- 主入口 launcher ----------------
add_executable(physics-simulator
    launcher/main.cpp
    common/ps_common.cpp)
ps_common_target_options(physics-simulator)
target_link_libraries(physics-simulator PRIVATE ${PS_QT_LIBS} ${PS_ZLIB_TARGET})
ps_windows_gui(physics-simulator)
ps_output_dir(physics-simulator "${CMAKE_SOURCE_DIR}")

# ---------------- 子程序 (CPU 引擎) ----------------
if(PS_BUILD_CPU)
    foreach(prog IN ITEMS nbody-gravity micro-particles fluid-particles)
        set(tgt "${prog}-cpu")
        add_executable(${tgt}
            "programs/${prog}/qt/sim_cpu.cpp"
            "programs/${prog}/qt/main.cpp"
            common/ps_common.cpp)
        ps_common_target_options(${tgt})
        if(MSVC)
            target_compile_options(${tgt} PRIVATE
                $<$<COMPILE_LANGUAGE:CXX>:/O2>
                $<$<COMPILE_LANGUAGE:CXX>:/arch:AVX2>
                $<$<COMPILE_LANGUAGE:CXX>:/openmp>)
        else()
            target_compile_options(${tgt} PRIVATE
                $<$<COMPILE_LANGUAGE:CXX>:-O3 -mavx2 -mfma -fopenmp -funroll-loops>)
            target_link_options(${tgt} PRIVATE -fopenmp)
        endif()
        target_link_libraries(${tgt} PRIVATE ${PS_QT_LIBS} ${PS_ZLIB_TARGET})
        ps_windows_gui(${tgt})
        ps_output_dir(${tgt} "${CMAKE_SOURCE_DIR}/programs/${prog}/qt")
    endforeach()
endif()

# ---------------- 子程序 (GPU 引擎, CUDA) ----------------
if(PS_HAVE_CUDA)
    foreach(prog IN ITEMS nbody-gravity micro-particles fluid-particles)
        add_executable(${prog}
            "programs/${prog}/qt/sim.cu"
            "programs/${prog}/qt/main.cpp"
            common/ps_common.cpp)
        ps_common_target_options(${prog})
        ps_use_cuda(${prog})
        # 主机端渲染 (main.cpp) 同样使用 OpenMP 并行, 仅作用于 CXX 源文件 (不影响 nvcc)
        if(MSVC)
            target_compile_options(${prog} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/openmp>)
        else()
            target_compile_options(${prog} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fopenmp>)
            target_link_options(${prog} PRIVATE -fopenmp)
        endif()
        target_link_libraries(${prog} PRIVATE ${PS_QT_LIBS} ${PS_ZLIB_TARGET})
        ps_windows_gui(${prog})
        ps_output_dir(${prog} "${CMAKE_SOURCE_DIR}/programs/${prog}/qt")
    endforeach()
endif()

# ---------------- 数学工具箱 (math-toolbox) ----------------
# 依赖: Qt5 Widgets + 可选 SLEEF (tools/mathlibs/sleef-build) + 可选 CUDA
set(PS_SLEEF_ROOT "${CMAKE_SOURCE_DIR}/tools/mathlibs/sleef-build" CACHE PATH "SLEEF 构建目录 (含 include/sleef.h, lib/sleef.lib, bin/sleef.dll)")
set(PS_HAVE_SLEEF FALSE)
if(EXISTS "${PS_SLEEF_ROOT}/include/sleef.h" AND EXISTS "${PS_SLEEF_ROOT}/lib/sleef.lib")
    set(PS_HAVE_SLEEF TRUE)
endif()
message(STATUS "SLEEF:      ${PS_HAVE_SLEEF} (${PS_SLEEF_ROOT})")

set(MT_DIR "${CMAKE_SOURCE_DIR}/programs/math-toolbox/qt")
set(MT_SOURCES
    "${MT_DIR}/latex.cpp"
    "${MT_DIR}/compile.cpp"
    "${MT_DIR}/ast_util.cpp"
    "${MT_DIR}/matrix.cpp"
    "${MT_DIR}/value.cpp"
    "${MT_DIR}/engine_cpu.cpp"
    "${MT_DIR}/plot.cpp"
    "${MT_DIR}/mathrender.cpp"
    "${MT_DIR}/main.cpp")

function(ps_add_math_toolbox tgt)
    if(PS_HAVE_CUDA)
        add_executable(${tgt} ${MT_SOURCES} "${MT_DIR}/engine_gpu.cu")
        ps_use_cuda(${tgt})
    else()
        add_executable(${tgt} ${MT_SOURCES} "${MT_DIR}/engine_stub.cpp")
    endif()
    ps_common_target_options(${tgt})
    target_include_directories(${tgt} PRIVATE "${MT_DIR}")
    target_link_libraries(${tgt} PRIVATE ${PS_QT_LIBS})
    if(MSVC)
        target_compile_options(${tgt} PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:/O2>
            $<$<COMPILE_LANGUAGE:CXX>:/arch:AVX2>
            $<$<COMPILE_LANGUAGE:CXX>:/openmp>)
    else()
        target_compile_options(${tgt} PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-O3 -mavx2 -mfma -fopenmp>)
        target_link_options(${tgt} PRIVATE -fopenmp)
    endif()
    if(PS_HAVE_SLEEF)
        target_include_directories(${tgt} PRIVATE "${PS_SLEEF_ROOT}/include")
        target_compile_definitions(${tgt} PRIVATE PS_HAVE_SLEEF)
        target_link_libraries(${tgt} PRIVATE "${PS_SLEEF_ROOT}/lib/sleef.lib")
        if(WIN32 AND EXISTS "${PS_SLEEF_ROOT}/bin/sleef.dll")
            add_custom_command(TARGET ${tgt} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${PS_SLEEF_ROOT}/bin/sleef.dll" "$<TARGET_FILE_DIR:${tgt}>/sleef.dll")
        endif()
    endif()
    # 安全 Rust LaTeX 预处理 (cxx FFI); 无 cargo 或启用 MSVC ASan 时回退到内置 C++ 实现
    if(PS_USE_RUST_LATEX AND PS_ENABLE_ASAN)
        message(STATUS "Rust LaTeX 预处理: ASan 构建使用 C++ 回退 (避免 MSVC 注解不匹配)")
    endif()
    if(PS_USE_RUST_LATEX AND NOT PS_ENABLE_ASAN)
        find_program(PS_CARGO_EXECUTABLE cargo HINTS "$ENV{USERPROFILE}/.cargo/bin" "$ENV{HOME}/.cargo/bin")
        if(PS_CARGO_EXECUTABLE)
            set(MT_RUST_DIR "${CMAKE_SOURCE_DIR}/programs/math-toolbox/rust")
            set(MT_RUST_TARGET "${CMAKE_BINARY_DIR}/mt-rust-target")
            if(MSVC)
                set(MT_RUST_LIB "${MT_RUST_TARGET}/release/mt_latex_safe.lib")
            else()
                set(MT_RUST_LIB "${MT_RUST_TARGET}/release/libmt_latex_safe.a")
            endif()
            if(NOT TARGET mt_rust_latex)
                add_custom_target(mt_rust_latex ALL
                    COMMAND ${CMAKE_COMMAND} -E env
                        "CARGO_TARGET_DIR=${MT_RUST_TARGET}" "RUSTFLAGS=-D warnings"
                        ${PS_CARGO_EXECUTABLE} build --release --manifest-path "${MT_RUST_DIR}/Cargo.toml"
                    COMMENT "构建安全 Rust LaTeX 预处理库 (cxx FFI)")
            endif()
            add_dependencies(${tgt} mt_rust_latex)
            target_compile_definitions(${tgt} PRIVATE PS_HAVE_RUST_LATEX)
            target_include_directories(${tgt} PRIVATE "${MT_RUST_DIR}/include")
            target_link_libraries(${tgt} PRIVATE "${MT_RUST_LIB}")
            if(MSVC)
                # Rust std 在 Windows 上默认引用的系统库 (Qt 工程默认不链接)
                target_link_libraries(${tgt} PRIVATE ws2_32 userenv ntdll synchronization)
            endif()
            message(STATUS "Rust LaTeX 预处理: ${PS_CARGO_EXECUTABLE} (cxx FFI)")
        else()
            message(STATUS "Rust LaTeX 预处理: 未找到 cargo, 使用 C++ 回退实现")
        endif()
    endif()
    ps_windows_gui(${tgt})
    ps_output_dir(${tgt} "${MT_DIR}")
endfunction()

if(PS_BUILD_CPU OR PS_HAVE_CUDA)
    ps_add_math_toolbox(math-toolbox-cpu)
endif()
if(PS_HAVE_CUDA)
    ps_add_math_toolbox(math-toolbox)
endif()

# ---------------- 汇总信息 ----------------
message(STATUS "physics-simulator 构建配置:")
message(STATUS "  Qt5:        ${Qt5_DIR}")
message(STATUS "  zlib:       ${PS_ZLIB_TARGET}")
message(STATUS "  GPU 引擎:   ${PS_HAVE_CUDA}")
message(STATUS "  SLEEF:      ${PS_HAVE_SLEEF}")
message(STATUS "  CPU 引擎:   ${PS_BUILD_CPU}")
