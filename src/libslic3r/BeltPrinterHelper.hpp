#ifndef slic3r_BeltPrinterHelper_hpp_
#define slic3r_BeltPrinterHelper_hpp_

#include "libslic3r.h"
#include "Point.hpp"
#include "Geometry.hpp"
#include "TriangleMesh.hpp"
#include "Model.hpp"
#include "Slicing.hpp"
#include <Eigen/Dense>
#include <unordered_map>
#include <string>

namespace Slic3r {

class ModelVolume;
class PrintObject;

class BeltPrinterHelper
{
public:
    BeltPrinterHelper() = default;
    ~BeltPrinterHelper() = default;

    // 为带式打印机计算居中变换矩阵 - 严格按照原始实现
    static Transform3d trafo_centered_for_angled_printer_by_volume(
        double gantry_angle, 
        const ModelVolume* pTargetVolume,
        const Transform3d& base_trafo
    );

    // 检查是否需要带式打印机变换
    static bool needs_belt_transformation(double gantry_angle);

    // 获取针对带式打印机调整的切片参数
    static SlicingParameters get_belt_slicing_parameters(
        const SlicingParameters& original_params,
        double gantry_angle,
        const ModelObject* model_object
    );

private:
    // 缓存相关的静态方法和数据
    struct TransformCache {
        Transform3d backup_trafo;
        Transform3d result_trafo;
        double gantry_angle;
        std::string key;
    };

    static std::unordered_map<const ModelVolume*, TransformCache> s_transform_cache;

    static bool has_volume_backup_cache(const ModelVolume* volume, const std::string& key, double gantry_angle);
    static Transform3d get_volume_backup_cache(const ModelVolume* volume, const std::string& key, double gantry_angle);
    static void set_volume_backup_cache(const ModelVolume* volume, const std::string& key, const Transform3d& trafo, double gantry_angle);
    static Transform3d get_volume_transform_cache(const ModelVolume* volume, const std::string& key, double gantry_angle);
    static void set_volume_transform_cache(const ModelVolume* volume, const std::string& key, const Transform3d& trafo, double gantry_angle);
};

} // namespace Slic3r

#endif // slic3r_BeltPrinterHelper_hpp_
