# Gcode渲染流程文档

## 概述

本文档详细描述了IdeaFormer（基于PrusaSlicer）中Gcode从解析到最终渲染显示的完整流程，并针对45°带式打印机的显示需求提供了实现方案。

## 1. Gcode渲染流程架构

### 1.1 整体流程图

```
Gcode文件 → GCodeProcessor → GCodeProcessorResult → GCodeViewer → OpenGL渲染
    ↓              ↓                ↓                  ↓            ↓
  文本解析      移动顶点生成      渲染数据结构        顶点缓冲区     屏幕显示
```

### 1.2 核心组件

1. **GCodeProcessor** (`src/libslic3r/GCode/GCodeProcessor.cpp`)
   - 解析Gcode文件
   - 处理G1, G2, G3等移动指令
   - 生成MoveVertex数据结构

2. **GCodeViewer** (`src/slic3r/GUI/GCodeViewer.cpp`)
   - 接收GCodeProcessorResult
   - 创建OpenGL顶点缓冲区
   - 管理渲染状态和显示

3. **BeltPrinterHelper** (`src/libslic3r/BeltPrinterHelper.cpp`)
   - 处理45°带式打印机的坐标变换
   - 提供变换矩阵计算

## 2. 详细渲染流程

### 2.1 Gcode解析阶段

**位置**: `GCodeProcessor::process_G1()` (line 2594-3020)

```cpp
// 关键代码位置：src/libslic3r/GCode/GCodeProcessor.cpp:4772-4817
void GCodeProcessor::store_move_vertex(EMoveType type, EMovePathType path_type)
{
    // 计算最终位置坐标（包含偏移）
    Vec3f final_position = Vec3f(
        m_end_position[X] + m_x_offset, 
        m_end_position[Y] + m_y_offset, 
        m_processing_start_custom_gcode ? m_first_layer_height : m_end_position[Z] - m_z_offset
    ) + m_extruder_offsets[m_extruder_id];
    
    // 存储到结果中
    m_result.moves.push_back({
        m_last_line_id,
        type,
        m_extrusion_role,
        m_extruder_id,
        m_cp_color.current,
        final_position,  // 这里是关键的坐标数据
        // ... 其他属性
    });
}
```

**处理内容**:
- 解析G1 X Y Z E F指令
- 计算绝对/相对坐标
- 应用打印床偏移 (m_x_offset, m_y_offset, m_z_offset)
- 应用挤出机偏移 (m_extruder_offsets)
- 生成MoveVertex结构

### 2.2 渲染数据生成阶段

**位置**: `GCodeViewer::refresh()` (line 1080-1279)

```cpp
// 关键代码位置：src/slic3r/GUI/GCodeViewer.cpp:2442-2529
for (size_t i = 0; i < m_moves_count; ++i) {
    const GCodeProcessorResult::MoveVertex& curr = gcode_result.moves[i];
    const GCodeProcessorResult::MoveVertex& prev = gcode_result.moves[i - 1];
    
    // 根据渲染类型生成顶点数据
    switch (t_buffer.render_primitive_type) {
        case TBuffer::ERenderPrimitiveType::Line:
            add_vertices_as_line(prev, curr, v_buffer);
            break;
        case TBuffer::ERenderPrimitiveType::Triangle:
            add_vertices_as_solid(prev, curr, t_buffer, vbuffer_id, v_buffer, move_id);
            break;
        // ...
    }
}
```

**处理内容**:
- 遍历所有MoveVertex
- 根据移动类型分类到不同的TBuffer
- 生成OpenGL顶点数据（位置、法线、颜色等）
- 支持线段和三角形两种渲染模式

### 2.3 顶点数据生成

**线段模式** (`add_vertices_as_line`, line 2039-2057):
```cpp
auto add_vertex = [&vertices](const Vec3f& position) {
    vertices.push_back(position.x());  // 直接使用MoveVertex中的position
    vertices.push_back(position.y());
    vertices.push_back(position.z());
};
```

**三角形模式** (`add_vertices_as_solid`, line 2080-2135):
```cpp
auto store_vertex = [](VertexBuffer& vertices, const Vec3f& position, const Vec3f& normal) {
    vertices.push_back(position.x());  // 位置坐标
    vertices.push_back(position.y());
    vertices.push_back(position.z());
    vertices.push_back(normal.x());    // 法线向量
    vertices.push_back(normal.y());
    vertices.push_back(normal.z());
};
```

### 2.4 OpenGL渲染阶段

**位置**: `GCodeViewer::render_toolpaths()` (line 3750-4000+)

```cpp
// 设置变换矩阵
const Camera& camera = wxGetApp().plater()->get_camera();
const Transform3d& view_matrix = camera.get_view_matrix();
shader->set_uniform("view_model_matrix", view_matrix * model_matrix);
shader->set_uniform("projection_matrix", camera.get_projection_matrix());

// 渲染顶点数据
glMultiDrawElements(GL_LINES, sizes.data(), GL_UNSIGNED_SHORT, offsets.data(), sizes.size());
```

**处理内容**:
- 设置OpenGL着色器
- 配置view_model_matrix和projection_matrix
- 使用glMultiDrawElements批量渲染
- 支持线段(GL_LINES)和三角形(GL_TRIANGLES)模式

## 3. 坐标变换流程

### 3.1 当前坐标变换链

```
Gcode坐标 → 打印床偏移 → 挤出机偏移 → OpenGL世界坐标 → 视图变换 → 投影变换 → 屏幕坐标
```

### 3.2 变换矩阵应用点

1. **GCodeProcessor阶段**: 应用打印床和挤出机偏移
2. **OpenGL渲染阶段**: 应用视图和投影变换

## 4. 45°带式打印机显示方案

### 4.1 问题分析

当前问题：
- 45°打印机的切片数据实际上是倾斜45°的
- 但Gcode显示仍按90°打印机方式显示
- 需要让显示符合45°打印机的实际几何关系

### 4.2 现有的45°变换支持

**位置**: `BeltPrinterHelper::trafo_centered_for_angled_printer_by_volume()` (line 114-183)

```cpp
// 45°带式打印机变换矩阵
Transform3dRowMajor belt_transform = Transform3dRowMajor::Identity();
double angle_rad = Geometry::deg2rad(gantry_angle);
double cos_angle_val = std::cos(angle_rad);
double sec_angle = 1.0 / cos_angle_val;  // secant of the angle

belt_transform.matrix() <<
    1.000000,  0.000000,  0.000000,    0.000000,
    0.000000,  0.000000,  sec_angle,   0.000000,
    0.000000, -1.000000,  1.000000,    0.000000,
    0.000000,  0.000000,  0.000000,    1.000000;
```

### 4.3 实现方案

#### 方案1: GCodeProcessor阶段变换（推荐）

**优点**: 
- 变换发生在数据生成阶段，一次变换，多次使用
- 不影响渲染性能
- 变换后的数据可以正确计算包围盒等

**实现位置**: `GCodeProcessor::store_move_vertex()`

```cpp
// 在store_move_vertex中应用45°变换
Vec3f final_position = Vec3f(
    m_end_position[X] + m_x_offset, 
    m_end_position[Y] + m_y_offset, 
    m_processing_start_custom_gcode ? m_first_layer_height : m_end_position[Z] - m_z_offset
) + m_extruder_offsets[m_extruder_id];

// 如果是45°打印机，应用变换
if (is_belt_printer_with_angle()) {
    Transform3d belt_transform = get_belt_transform_matrix(gantry_angle);
    final_position = (belt_transform * final_position.cast<double>()).cast<float>();
}
```

#### 方案2: GCodeViewer顶点生成阶段变换

**优点**: 
- 不修改核心GCodeProcessor逻辑
- 可以选择性地对不同类型的移动应用变换

**实现位置**: `add_vertices_as_line()` 和 `add_vertices_as_solid()`

```cpp
auto add_vertex = [&vertices, &belt_transform](const Vec3f& position) {
    Vec3f transformed_pos = position;
    if (is_belt_printer_with_angle()) {
        transformed_pos = (belt_transform * position.cast<double>()).cast<float>();
    }
    vertices.push_back(transformed_pos.x());
    vertices.push_back(transformed_pos.y());
    vertices.push_back(transformed_pos.z());
};
```

#### 方案3: OpenGL着色器变换

**优点**: 
- 完全在GPU端处理，不修改CPU端数据
- 可以实时切换显示模式

**实现位置**: 修改`render_toolpaths()`中的变换矩阵

```cpp
Transform3d model_matrix = Transform3d::Identity();
if (is_belt_printer_with_angle()) {
    model_matrix = get_belt_transform_matrix(gantry_angle);
}
shader->set_uniform("view_model_matrix", view_matrix * model_matrix);
```

### 4.4 推荐实现方案

**推荐使用方案1**，原因：
1. 性能最优：变换只在数据生成时执行一次
2. 数据一致性：所有相关计算（包围盒、碰撞检测等）都基于正确的坐标
3. 维护性好：变换逻辑集中在一个地方

### 4.5 具体实现步骤

1. **在GCodeProcessor中添加45°变换支持**:
   - 添加gantry_angle参数传递
   - 在store_move_vertex中应用变换
   - 确保arc interpolation points也被正确变换

2. **修改GCodeViewer以支持45°显示**:
   - 传递打印机配置参数
   - 更新包围盒计算
   - 调整相机视角和显示范围

3. **测试和验证**:
   - 验证变换后的坐标正确性
   - 确保渲染性能不受影响
   - 测试不同角度的带式打印机

## 5. 关键文件和函数

### 5.1 核心文件
- `src/libslic3r/GCode/GCodeProcessor.cpp` - Gcode解析和处理
- `src/libslic3r/GCode/GCodeProcessor.hpp` - 数据结构定义
- `src/slic3r/GUI/GCodeViewer.cpp` - 渲染管理
- `src/slic3r/GUI/GCodeViewer.hpp` - 渲染数据结构
- `src/libslic3r/BeltPrinterHelper.cpp` - 45°变换支持

### 5.2 关键函数
- `GCodeProcessor::store_move_vertex()` - 存储移动顶点
- `GCodeViewer::refresh()` - 刷新渲染数据
- `GCodeViewer::render_toolpaths()` - 渲染工具路径
- `BeltPrinterHelper::trafo_centered_for_angled_printer_by_volume()` - 45°变换

## 6. 总结

Gcode渲染流程是一个复杂的多阶段过程，从文本解析到最终的OpenGL渲染。对于45°带式打印机的支持，最佳方案是在GCodeProcessor阶段应用坐标变换，这样可以确保数据一致性和最佳性能。

实现45°显示需要：
1. 在数据生成阶段应用正确的变换矩阵
2. 确保所有相关的坐标计算都使用变换后的数据
3. 适当调整显示参数以获得最佳的视觉效果

