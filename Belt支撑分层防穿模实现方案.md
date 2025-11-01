# Belt支撑分层防穿模实现方案

## 一、核心思路

### 传统方法的问题
```
模型         支撑（3D生成）
  ┃            ║
  ┃████████████║  ← 穿模！连接面直接穿过模型
  ┃            ║
  ╰────────────╝
```

### 新方法：分层处理
```
模型         支撑（按层生成）
  ┃            ║
  ┃████        ║  ← Layer 3: 检测到模型，避开
  ┃      ██████║  ← Layer 2: 只在无模型区域生成
  ┃            ║  ← Layer 1: 无阻挡，正常生成
  ╰────────────╝
```

### 关键优势
- ✅ **2D布尔运算**：每层独立处理，速度快
- ✅ **精确避让**：精确知道哪里有模型遮挡
- ✅ **不丢失支撑**：只去除真正穿模的部分
- ✅ **分层可视化**：易于调试和理解

---

## 二、算法流程

### 整体流程图

```
1. 支撑面检测
   ↓
2. 按Z高度分层 (Layer Grouping)
   ↓
3. 对每层执行：
   ├─ 3.1 获取支撑区域轮廓 (Support Polygons)
   ├─ 3.2 获取模型切片轮廓 (Model Polygons)  
   ├─ 3.3 2D布尔差运算 (Support - Model)
   └─ 3.4 生成有效支撑区域 (Valid Support Areas)
   ↓
4. 垂直连接相邻层 (Layer Connection)
   ├─ 4.1 匹配相邻层的区域
   ├─ 4.2 只为连续区域生成连接面
   └─ 4.3 避开模型遮挡区域
   ↓
5. 合并生成最终网格 (Final Mesh)
```

---

## 三、详细实现步骤

### 步骤1：支撑面检测（保持原样）

**位置**：`BeltSupport.cpp::detect_support_faces()`

保持现有逻辑，但添加Z高度信息：

```cpp
struct BeltSupportFace {
    // ... 现有字段 ...
    float z_min;  // 🆕 面的最低Z坐标
    float z_max;  // 🆕 面的最高Z坐标
};

// 在检测时计算
float z_min = std::min({v1.z(), v2.z(), v3.z()});
float z_max = std::max({v1.z(), v2.z(), v3.z()});
support_face.z_min = z_min;
support_face.z_max = z_max;
```

---

### 步骤2：按Z高度分层

**新函数**：`BeltSupportMeshCreator::group_support_faces_by_layer()`

```cpp
struct SupportLayer {
    float z_height;                      // 层高度
    std::vector<BeltSupportFace> faces;  // 该层的支撑面
    ExPolygons support_polygons;         // 支撑区域轮廓（2D）
    ExPolygons model_polygons;           // 模型区域轮廓（2D）
    ExPolygons valid_polygons;           // 有效支撑区域（支撑-模型）
};

std::vector<SupportLayer> group_support_faces_by_layer(
    const std::vector<BeltSupportFace>& support_faces,
    const TriangleMesh& model_mesh,
    float layer_height = 0.2f)  // 层高
{
    std::vector<SupportLayer> layers;
    
    // 1. 确定Z范围
    float z_min = std::numeric_limits<float>::max();
    float z_max = std::numeric_limits<float>::lowest();
    
    for (const auto& face : support_faces) {
        z_min = std::min(z_min, face.z_min);
        z_max = std::max(z_max, face.z_max);
    }
    
    // 2. 创建层
    int num_layers = std::ceil((z_max - z_min) / layer_height) + 1;
    layers.resize(num_layers);
    
    for (int i = 0; i < num_layers; ++i) {
        layers[i].z_height = z_min + i * layer_height;
    }
    
    // 3. 将支撑面分配到对应层
    for (const auto& face : support_faces) {
        // 找到面覆盖的所有层
        int layer_start = (face.z_min - z_min) / layer_height;
        int layer_end = (face.z_max - z_min) / layer_height;
        
        for (int layer_idx = layer_start; layer_idx <= layer_end; ++layer_idx) {
            if (layer_idx >= 0 && layer_idx < num_layers) {
                layers[layer_idx].faces.push_back(face);
            }
        }
    }
    
    return layers;
}
```

---

### 步骤3：每层提取2D轮廓并做布尔运算

**新函数**：`process_layer_polygons()`

```cpp
void process_layer_polygons(
    SupportLayer& layer,
    const TriangleMesh& model_mesh)
{
    // 3.1 从支撑面提取2D轮廓
    Polygons support_polys;
    for (const auto& face : layer.faces) {
        // 将3D三角形投影到XY平面
        Polygon triangle_poly;
        for (const Vec3f& v : face.vertices) {
            // 只要顶点的Z坐标接近当前层高度
            if (std::abs(v.z() - layer.z_height) < 0.5f) {  // 容差0.5mm
                triangle_poly.points.push_back(Point(scale_(v.x()), scale_(v.y())));
            }
        }
        
        if (triangle_poly.points.size() >= 3) {
            support_polys.push_back(triangle_poly);
        }
    }
    
    // 合并重叠的多边形
    layer.support_polygons = union_ex(support_polys);
    
    // 3.2 切片模型获取该层的轮廓
    // 使用OrcaSlicer现有的切片功能
    std::vector<ExPolygons> model_slices = slice_mesh(
        model_mesh.its,
        {layer.z_height},  // 只切一层
        0.001f  // 容差
    );
    
    if (!model_slices.empty()) {
        layer.model_polygons = model_slices[0];
    }
    
    // 3.3 布尔差运算：支撑区域 - 模型区域
    layer.valid_polygons = diff_ex(layer.support_polygons, layer.model_polygons);
    
    BOOST_LOG_TRIVIAL(info) << "Layer " << layer.z_height 
                           << ": support=" << layer.support_polygons.size()
                           << ", model=" << layer.model_polygons.size()
                           << ", valid=" << layer.valid_polygons.size();
}
```

---

### 步骤4：垂直连接相邻层

**新函数**：`connect_layers_vertically()`

这是**关键步骤**，避免连接面穿模：

```cpp
struct LayerConnection {
    int layer_index;              // 层索引
    ExPolygons top_polygons;      // 顶部轮廓
    ExPolygons bottom_polygons;   // 底部轮廓
    std::vector<Vec3i32> faces;   // 连接的三角形
};

std::vector<LayerConnection> connect_layers_vertically(
    const std::vector<SupportLayer>& layers)
{
    std::vector<LayerConnection> connections;
    
    // 遍历相邻层对
    for (size_t i = 0; i < layers.size() - 1; ++i) {
        const SupportLayer& layer_top = layers[i + 1];
        const SupportLayer& layer_bottom = layers[i];
        
        LayerConnection conn;
        conn.layer_index = i;
        conn.top_polygons = layer_top.valid_polygons;
        conn.bottom_polygons = layer_bottom.valid_polygons;
        
        // 4.1 找到两层的公共区域（重叠部分）
        ExPolygons common_area = intersection_ex(
            layer_top.valid_polygons,
            layer_bottom.valid_polygons
        );
        
        if (common_area.empty()) {
            BOOST_LOG_TRIVIAL(debug) << "No overlap between layer " 
                                    << i << " and " << (i+1);
            continue;  // 没有重叠，不需要连接
        }
        
        // 4.2 为重叠区域创建垂直连接
        for (const ExPolygon& region : common_area) {
            // 提取外轮廓
            const Polygon& outline = region.contour;
            
            // 创建顶部和底部的3D顶点
            std::vector<Vec3f> top_vertices_3d;
            std::vector<Vec3f> bottom_vertices_3d;
            
            for (const Point& pt : outline.points) {
                float x = unscale<float>(pt.x());
                float y = unscale<float>(pt.y());
                
                top_vertices_3d.push_back(Vec3f(x, y, layer_top.z_height));
                bottom_vertices_3d.push_back(Vec3f(x, y, layer_bottom.z_height));
            }
            
            // 4.3 创建ruled surface连接
            size_t n = outline.points.size();
            for (size_t j = 0; j < n; ++j) {
                size_t next = (j + 1) % n;
                
                // 创建四边形的两个三角形
                // 注意：这里的连接都在valid_polygons内，保证不穿模
                size_t top_curr = j;
                size_t top_next = next;
                size_t bottom_curr = j + n;
                size_t bottom_next = next + n;
                
                conn.faces.emplace_back(top_curr, bottom_curr, top_next);
                conn.faces.emplace_back(top_next, bottom_curr, bottom_next);
            }
        }
        
        connections.push_back(conn);
    }
    
    return connections;
}
```

---

### 步骤5：生成最终网格

**修改**：`BeltSupportMeshCreator::create_support_mesh_for_object()`

```cpp
std::unique_ptr<BeltSupportMesh> create_support_mesh_for_object_layered(
    const PrintObject& object,
    const std::vector<BeltSupportFace>& support_faces)
{
    auto result = std::make_unique<BeltSupportMesh>();
    
    // 1. 按层分组
    std::vector<SupportLayer> layers = group_support_faces_by_layer(
        support_faces,
        object.model_object()->raw_mesh(),
        0.2f  // 层高，可配置
    );
    
    BOOST_LOG_TRIVIAL(info) << "Grouped into " << layers.size() << " layers";
    
    // 2. 处理每层的2D轮廓
    for (auto& layer : layers) {
        process_layer_polygons(layer, object.model_object()->raw_mesh());
    }
    
    // 3. 垂直连接相邻层
    std::vector<LayerConnection> connections = connect_layers_vertically(layers);
    
    BOOST_LOG_TRIVIAL(info) << "Created " << connections.size() << " layer connections";
    
    // 4. 转换为3D网格
    std::vector<Vec3f> all_vertices;
    std::vector<Vec3i32> all_faces;
    
    // 4.1 添加顶层（屋顶）
    for (const auto& layer : layers) {
        if (layer.valid_polygons.empty()) continue;
        
        for (const ExPolygon& expoly : layer.valid_polygons) {
            // 三角剖分2D多边形
            std::vector<Vec3d> triangles = triangulate_expolygon_3d(expoly, layer.z_height);
            
            for (size_t i = 0; i < triangles.size(); i += 3) {
                size_t offset = all_vertices.size();
                all_vertices.push_back(triangles[i].cast<float>());
                all_vertices.push_back(triangles[i+1].cast<float>());
                all_vertices.push_back(triangles[i+2].cast<float>());
                all_faces.emplace_back(offset, offset+1, offset+2);
            }
        }
    }
    
    // 4.2 添加连接面
    for (const auto& conn : connections) {
        size_t offset = all_vertices.size();
        // ... 添加连接面的顶点和三角形 ...
    }
    
    // 4.3 添加底面（投影到Z=0）
    const auto& bottom_layer = layers.front();
    for (const ExPolygon& expoly : bottom_layer.valid_polygons) {
        // 三角剖分并投影到Z=0
        std::vector<Vec3d> triangles = triangulate_expolygon_3d(expoly, 0.0);
        // ... 添加底面三角形（法向量翻转）...
    }
    
    // 5. 创建最终网格
    result->combined_mesh = TriangleMesh(all_vertices, all_faces);
    repair_mesh(result->combined_mesh);
    
    return result;
}
```

---

## 四、代码集成位置

### 新增文件
建议创建专门的文件处理分层逻辑：

```
src/libslic3r/Support/BeltSupportLayered.hpp
src/libslic3r/Support/BeltSupportLayered.cpp
```

### 修改现有文件

#### 1. BeltSupportCommon.hpp
添加新结构：
```cpp
struct SupportLayer {
    float z_height;
    std::vector<BeltSupportFace> faces;
    ExPolygons support_polygons;
    ExPolygons model_polygons;
    ExPolygons valid_polygons;
};

struct LayerConnection {
    int layer_index;
    ExPolygons top_polygons;
    ExPolygons bottom_polygons;
    std::vector<Vec3i32> faces;
};
```

#### 2. BeltSupportMeshCreator.hpp
添加新方法：
```cpp
class BeltSupportMeshCreator {
    // ... 现有方法 ...
    
    // 🆕 分层方法
    std::vector<SupportLayer> group_support_faces_by_layer(
        const std::vector<BeltSupportFace>& support_faces,
        const TriangleMesh& model_mesh,
        float layer_height);
    
    void process_layer_polygons(
        SupportLayer& layer,
        const TriangleMesh& model_mesh);
    
    std::vector<LayerConnection> connect_layers_vertically(
        const std::vector<SupportLayer>& layers);
};
```

#### 3. BeltSupport.cpp
在 `detect_support_faces` 中添加Z高度信息：
```cpp
// 第327行附近
support_face.z_min = std::min({v1.z(), v2.z(), v3.z()});
support_face.z_max = std::max({v1.z(), v2.z(), v3.z()});
```

---

## 五、性能分析

### 复杂度对比

| 操作 | 传统方法 | 分层方法 |
|------|---------|---------|
| **支撑面检测** | O(n) | O(n) |
| **网格生成** | O(n) | O(n × layers) |
| **穿模检测** | O(n × m) 3D | O(layers × k) 2D |
| **总复杂度** | O(n × m) | O(n × layers × k) |

**说明**：
- n = 支撑面数量
- m = 模型三角形数量
- layers = 层数（通常50-200）
- k = 每层2D多边形数量（通常 << m）

### 预期性能

对于Benchy船模型：
- 模型三角形：~3000
- 支撑面：~500
- 层数：~100
- 每层多边形：~20

**分层方法**：
- 2D布尔运算：100层 × 20多边形 = 快速
- 估计耗时：<2秒

**3D布尔运算（对比）**：
- 3D网格：500三角形 vs 3000三角形
- 估计耗时：>30秒

---

## 六、优化建议

### 优化1：自适应层高
```cpp
// 在支撑密集区域使用更细的层高
float get_adaptive_layer_height(const std::vector<BeltSupportFace>& faces, float z) {
    int face_count = count_faces_at_height(faces, z, 1.0f);  // 1mm范围内的面数
    
    if (face_count > 50) return 0.1f;  // 密集区域：0.1mm
    if (face_count > 20) return 0.2f;  // 中等区域：0.2mm
    return 0.5f;  // 稀疏区域：0.5mm
}
```

### 优化2：并行处理层
```cpp
#include <tbb/parallel_for.h>

// 并行处理每层的2D轮廓
tbb::parallel_for(
    tbb::blocked_range<size_t>(0, layers.size()),
    [&](const tbb::blocked_range<size_t>& range) {
        for (size_t i = range.begin(); i < range.end(); ++i) {
            process_layer_polygons(layers[i], model_mesh);
        }
    }
);
```

### 优化3：缓存模型切片
```cpp
// 模型切片结果可以重用（如果已经做过对象切片）
std::vector<ExPolygons> model_slices = object.get_layer_slices();  // 复用现有切片
```

---

## 七、调试与可视化

### 调试输出
为每层生成调试文件：

```cpp
void save_layer_debug_info(const SupportLayer& layer, int layer_index) {
    std::ofstream file("layer_" + std::to_string(layer_index) + ".txt");
    
    file << "Z Height: " << layer.z_height << "\n";
    file << "Support Faces: " << layer.faces.size() << "\n";
    file << "Support Polygons: " << layer.support_polygons.size() << "\n";
    file << "Model Polygons: " << layer.model_polygons.size() << "\n";
    file << "Valid Polygons: " << layer.valid_polygons.size() << "\n";
    
    // 输出多边形顶点
    file << "\n=== Valid Support Polygons ===\n";
    for (const ExPolygon& expoly : layer.valid_polygons) {
        file << "Polygon with " << expoly.contour.points.size() << " points\n";
        for (const Point& pt : expoly.contour.points) {
            file << "  " << unscale<double>(pt.x()) << ", " 
                 << unscale<double>(pt.y()) << "\n";
        }
    }
}
```

### 日志级别
```cpp
BOOST_LOG_TRIVIAL(info) << "=== Layer " << layer_idx << " ===";
BOOST_LOG_TRIVIAL(info) << "  Z: " << layer.z_height;
BOOST_LOG_TRIVIAL(info) << "  Support area: " 
                       << calculate_polygons_area(layer.support_polygons);
BOOST_LOG_TRIVIAL(info) << "  Model area: " 
                       << calculate_polygons_area(layer.model_polygons);
BOOST_LOG_TRIVIAL(info) << "  Valid area: " 
                       << calculate_polygons_area(layer.valid_polygons);
BOOST_LOG_TRIVIAL(warning) << "  Blocked percentage: " 
                          << (blocked_area / total_area * 100) << "%";
```

---

## 八、与现有系统集成

### 配置开关
添加配置选项让用户选择：

```cpp
// BeltSupportParameters
struct BeltSupportParameters {
    // ... 现有参数 ...
    
    bool use_layered_generation = true;  // 🆕 使用分层生成
    float layer_height = 0.2f;           // 🆕 分层高度
};
```

### 兼容性处理
```cpp
std::unique_ptr<BeltSupportMesh> create_support_mesh_for_object(
    const PrintObject& object,
    const std::vector<BeltSupportFace>& support_faces)
{
    if (m_params.use_layered_generation) {
        // 使用新的分层方法
        return create_support_mesh_for_object_layered(object, support_faces);
    } else {
        // 使用传统方法
        return create_support_mesh_for_object_traditional(object, support_faces);
    }
}
```

---

## 九、测试用例

### 测试1：简单立方体
```cpp
void test_simple_cube() {
    // 10mm × 10mm × 10mm立方体
    // 预期：底部需要支撑，不应穿模
}
```

### 测试2：悬臂结构
```cpp
void test_overhang() {
    // L形悬臂
    // 预期：悬臂部分有支撑，垂直部分无穿模
}
```

### 测试3：复杂模型（Benchy船）
```cpp
void test_benchy() {
    // 3DBenchy船
    // 预期：船舱内部支撑正常，不穿透船壁
}
```

---

## 十、总结

### 核心优势

1. **速度快** ⚡
   - 2D布尔运算比3D快100倍+
   - 可并行处理每层
   - 可复用模型切片数据

2. **精确避让** 🎯
   - 逐层检测模型轮廓
   - 只去除真正穿模的部分
   - 支撑完整性好

3. **易于调试** 🔍
   - 每层独立，易于可视化
   - 日志清晰，便于分析
   - 可单独测试某一层

4. **可扩展** 🚀
   - 可添加自适应层高
   - 可添加局部加密
   - 可集成更多优化策略

### 实施步骤

1. **阶段1**：实现基础分层逻辑（1-2天）
2. **阶段2**：实现2D布尔运算（1天）
3. **阶段3**：实现垂直连接（2-3天）
4. **阶段4**：性能优化和调试（2-3天）
5. **阶段5**：集成和测试（2-3天）

**总计**：约1-2周完成

### 下一步行动

如果你认同这个方案，我可以开始：
1. ✅ 创建 `BeltSupportLayered.hpp/cpp` 文件
2. ✅ 实现分层逻辑
3. ✅ 实现2D布尔运算
4. ✅ 集成到现有系统

**准备好开始实施了吗？** 🚀

---

## 附录：参考代码

### A1. 三角剖分2D多边形
```cpp
#include "libslic3r/Triangulation.hpp"

std::vector<Vec3d> triangulate_expolygon_3d(const ExPolygon& expoly, float z_height) {
    std::vector<Vec3d> result;
    
    // 使用OrcaSlicer现有的三角剖分
    std::vector<Vec2d> vertices;
    std::vector<Vec3i> indices;
    
    triangulate_expolygon(expoly, &vertices, &indices);
    
    for (const Vec3i& tri : indices) {
        for (int i = 0; i < 3; ++i) {
            const Vec2d& v2d = vertices[tri[i]];
            result.push_back(Vec3d(v2d.x(), v2d.y(), z_height));
        }
    }
    
    return result;
}
```

### A2. 计算多边形面积
```cpp
double calculate_polygons_area(const ExPolygons& polygons) {
    double total_area = 0.0;
    for (const ExPolygon& expoly : polygons) {
        total_area += expoly.area();
    }
    return unscale<double>(unscale<double>(total_area));  // 转换为mm²
}
```

---

**文档版本**: v1.0  
**创建日期**: 2025-01-28  
**作者**: AI Assistant  
**状态**: 待实施

