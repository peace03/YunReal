// Runs the engine's own J-4b face sculpt on a raw mesh and writes the result, so Blender can render the same head.
// The eyeballs are the engine's too (animation::fit_eye, with the inputs runtime_character_skin.cpp gives it).
// Input: u32 nv, ni; vec3 pos[nv], nrm[nv]; u32 idx[ni]; f32 head_weight[nv]; vec3 head_joint.
#include "yunreal/facial/face_sculpt.hpp"
#include "face_internal.hpp"
#include "yunreal/animation/skin_look.hpp"
#include <cstdio>
#include <fstream>
#include <iterator>
using namespace yr;
template <class T> void get(std::ifstream& f, std::vector<T>& v, size_t n) { v.resize(n); f.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(n * sizeof(T))); }
int main(int argc, char** argv) {
    if (argc < 4) return 2;
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<u32> h, idx; std::vector<Vec3> p, n, j; std::vector<f32> w;
    get(f, h, 2); get(f, p, h[0]); get(f, n, h[0]); get(f, idx, h[1]); get(f, w, h[0]); get(f, j, 1);
    std::ifstream r(argv[2], std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(r)), std::istreambuf_iterator<char>());
    auto recipe = facial::parse_face_recipe(text);
    if (!recipe) { std::puts(recipe.error().message.c_str()); return 1; }
    facial::FaceBuildParams params; params.head_joint = j[0];
    auto s = facial::sculpt_face(p, n, idx, w, params, *recipe);
    if (!s) { std::puts(s.error().message.c_str()); return 1; }
    std::ofstream o(argv[3], std::ios::binary);
    const u32 c[3] = {static_cast<u32>(s->positions.size()), static_cast<u32>(s->indices.size()), static_cast<u32>(s->parents.size())};
    o.write(reinterpret_cast<const char*>(c), sizeof c);
    o.write(reinterpret_cast<const char*>(s->positions.data()), static_cast<std::streamsize>(c[0] * sizeof(Vec3)));
    o.write(reinterpret_cast<const char*>(s->indices.data()), static_cast<std::streamsize>(c[1] * 4));
    o.write(reinterpret_cast<const char*>(s->parents.data()), static_cast<std::streamsize>(c[2] * 8));
    facial::FaceBuildParams fine = params;
    fine.rest_normals = n; fine.rest_indices = idx; fine.refined_parents = s->parents;
    std::vector<f32> fw = w;
    for (const auto& [a, b] : s->parents) fw.push_back(0.5f * (fw[a] + fw[b]));
    facial::FaceBuildReport rep; facial::FaceRegions reg;
    auto shapes = facial::build_arkit_face_shapes(s->positions, s->normals, s->indices, fw, fine, &rep, &reg);
    if (!shapes) { std::puts(shapes.error().message.c_str()); return 1; }
    const auto& l = rep.landmarks;
    animation::SkinFaceInput in{.head_joint = j[0], .head_height = l.head_height, .mouth_centre = l.mouth_center, .mouth_left = l.mouth_corner_left,
                                .mouth_right = l.mouth_corner_right, .eye = {l.eye_left, l.eye_right}, .eye_half_width = l.eye_half_width,
                                .nose_tip = l.nose_tip, .chin = l.chin, .rims = reg.pinned_rims};
    if (in.eye[0].x < in.eye[1].x) std::swap(in.eye[0], in.eye[1]);
    for (u32 side = 0; side < 2u; ++side) {
        auto e = animation::fit_eye(s->positions, in, side);
        if (!e) { std::puts(e.error().message.c_str()); return 1; }
        o.write(reinterpret_cast<const char*>(&e->centre), 12); o.write(reinterpret_cast<const char*>(&e->half_width), 4);
        o.write(reinterpret_cast<const char*>(e->upper.data()), 12); o.write(reinterpret_cast<const char*>(e->lower.data()), 12);
        o.write(reinterpret_cast<const char*>(&e->ball), 12); o.write(reinterpret_cast<const char*>(&e->radius), 4);
        std::printf("eye %u: opening %.1f x %.1f mm, ball radius %.1f mm\n", side, e->half_width * 2000.0f, (e->upper[0] - e->lower[0]) * 1000.0f, e->radius * 1000.0f);
    }
    std::printf("%u vertices, max move %.1f mm, eye width %.1f\n", c[0], s->max_move_m * 1000.0f, s->after.eye_width);
}
