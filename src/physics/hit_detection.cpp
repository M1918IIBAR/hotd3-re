// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "physics/hit_detection.h"
#include <cmath>
#include <algorithm>

namespace hotd3 {

Ray HitDetection::screen_to_ray(const Vec2& screen_pos, const Vec2& screen_size,
                                const Mat4& view, const Mat4& projection) {
    Ray ray{};
    const f32 w = (screen_size.x > 0.0f) ? screen_size.x : 1.0f;
    const f32 h = (screen_size.y > 0.0f) ? screen_size.y : 1.0f;

    // Normalized Device Coordinates [-1, 1]
    const f32 ndc_x = (2.0f * screen_pos.x) / w - 1.0f;
    const f32 ndc_y = 1.0f - (2.0f * screen_pos.y) / h;

    // Unproject from clip space to view space (left-handed row-major perspective)
    const f32 proj_x = (std::abs(projection.m[0][0]) > 1e-6f) ? projection.m[0][0] : 1.0f;
    const f32 proj_y = (std::abs(projection.m[1][1]) > 1e-6f) ? projection.m[1][1] : 1.0f;
    const Vec3 view_dir = { ndc_x / proj_x, ndc_y / proj_y, 1.0f };

    // Transform direction from view space to world space using R^T (transpose of upper-left 3x3)
    Vec3 world_dir = {
        view.m[0][0] * view_dir.x + view.m[0][1] * view_dir.y + view.m[0][2] * view_dir.z,
        view.m[1][0] * view_dir.x + view.m[1][1] * view_dir.y + view.m[1][2] * view_dir.z,
        view.m[2][0] * view_dir.x + view.m[2][1] * view_dir.y + view.m[2][2] * view_dir.z
    };

    // Extract camera world position: eye = -(R^T * t), where t = row 3 of view
    const f32 tx = view.m[3][0];
    const f32 ty = view.m[3][1];
    const f32 tz = view.m[3][2];
    ray.origin = {
        -(view.m[0][0] * tx + view.m[0][1] * ty + view.m[0][2] * tz),
        -(view.m[1][0] * tx + view.m[1][1] * ty + view.m[1][2] * tz),
        -(view.m[2][0] * tx + view.m[2][1] * ty + view.m[2][2] * tz)
    };

    const f32 len = std::sqrt(world_dir.x * world_dir.x +
                              world_dir.y * world_dir.y +
                              world_dir.z * world_dir.z);
    if (len > 1e-5f) {
        ray.direction = { world_dir.x / len, world_dir.y / len, world_dir.z / len };
    } else {
        ray.direction = { 0.0f, 0.0f, 1.0f };
    }

    return ray;
}

bool HitDetection::intersect_ray_sphere(const Ray& ray, const SphereCollider& sphere, HitResult& out_result) {
    Vec3 oc = { ray.origin.x - sphere.center.x,
                ray.origin.y - sphere.center.y,
                ray.origin.z - sphere.center.z };

    f32 b = oc.x * ray.direction.x + oc.y * ray.direction.y + oc.z * ray.direction.z;
    f32 c = (oc.x * oc.x + oc.y * oc.y + oc.z * oc.z) - (sphere.radius * sphere.radius);

    f32 discriminant = b * b - c;
    if (discriminant < 0.0f) {
        return false;
    }

    f32 t = -b - std::sqrt(discriminant);
    if (t < 0.0f) {
        t = -b + std::sqrt(discriminant);
        if (t < 0.0f) {
            return false;
        }
    }

    out_result.hit = true;
    out_result.distance = t;
    out_result.hit_point = {
        ray.origin.x + ray.direction.x * t,
        ray.origin.y + ray.direction.y * t,
        ray.origin.z + ray.direction.z * t
    };
    out_result.hit_normal = {
        (out_result.hit_point.x - sphere.center.x) / sphere.radius,
        (out_result.hit_point.y - sphere.center.y) / sphere.radius,
        (out_result.hit_point.z - sphere.center.z) / sphere.radius
    };
    out_result.body_part = sphere.body_part;
    out_result.target_id = sphere.target_id;

    return true;
}

std::vector<HitResult> HitDetection::cast_shotgun_blast(const Ray& center_ray,
                                                        const std::vector<SphereCollider>& targets,
                                                        f32 /*spread_angle*/,
                                                        u32 /*pellet_count*/) {
    std::vector<HitResult> hits;

    for (const auto& sphere : targets) {
        HitResult result{};
        if (intersect_ray_sphere(center_ray, sphere, result)) {
            hits.push_back(result);
        }
    }

    std::sort(hits.begin(), hits.end(), [](const HitResult& a, const HitResult& b) {
        return a.distance < b.distance;
    });

    return hits;
}

} // namespace hotd3
