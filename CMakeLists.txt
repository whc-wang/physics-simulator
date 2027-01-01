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
            $<$<COMPILE_LANGUAGE:CXX>:/bigobj>)
        # nvcc 调用的主机编译器同样需要 UTF-8 源码解释 (/utf-8);
        # CUDA 13+ 的 CCCL 头文件要求 MSVC 标准预处理器 (/Zc:preprocessor)
        target_compile_options(${tgt} PRIVATE
            $<$<COMPILE_LANGUAGE:CUDA>:-O3>
            $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/utf-8>
            $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/Zc:preprocessor>
            $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/bigobj>)
    else()
        target_compile_options(${tgt} PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:-O2 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wformat=2 -Wformat-security>
            $<$<COMPILE_LANGUAGE:CUDA>:-O3>)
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
        endif()
        target_link_libraries(${prog} PRIVATE ${PS_QT_LIBS} ${PS_ZLIB_TARGET})
        ps_windows_gui(${prog})
        ps_output_dir(${prog} "${CMAKE_SOURCE_DIR}/programs/${prog}/qt")
    endforeach()
endif()

# ---------------- 汇总信息 ----------------
message(STATUS "physics-simulator 构建配置:")
message(STATUS "  Qt5:        ${Qt5_DIR}")
message(STATUS "  zlib:       ${PS_ZLIB_TARGET}")
message(STATUS "  GPU 引擎:   ${PS_HAVE_CUDA}")
message(STATUS "  CPU 引擎:   ${PS_BUILD_CPU}")
