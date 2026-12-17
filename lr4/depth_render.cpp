// ЛР4 «Формирование изображения трехмерной поверхности», вариант 10.
// C++, модели Ламберта, Фонга–Блинна и Торренса–Сперроу, изображение в BMP.
// Оболочка пишется в OBJ, STL или PLY (ASCII). Параметры — в JSON.
//
// Сборка (MinGW, GLFW нужен только для окна проверки оболочки):
//   g++ -std=c++17 -O2 depth_render.cpp -o depth_render.exe -I <glfw>/include -L <glfw>/lib-mingw-w64 -lglfw3 -lopengl32 -lgdi32 -luser32 -lshell32
// Без окна: добавить -DNO_GL.
//
// Запуск: depth_render.exe config.json [--view]

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef NO_GL
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#include <GLFW/glfw3.h>
#endif

static const double kPi = 3.14159265358979323846;

struct Vec3 {
    double x = 0, y = 0, z = 0;
};
static Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static Vec3 operator*(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
static Vec3 operator*(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
static double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static double length(Vec3 a) { return std::sqrt(dot(a, a)); }
static Vec3 normalize(Vec3 a) {
    double L = length(a);
    if (L < 1e-15) return {0, 0, 1};
    return a * (1.0 / L);
}
static double clamp01(double v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
static Vec3 clamp01(Vec3 c) { return {clamp01(c.x), clamp01(c.y), clamp01(c.z)}; }

struct DepthMemory {
    int height = 0, width = 0;
    std::vector<double> data;
};
struct Vertex { Vec3 p; Vec3 n; };
struct Face { int v1, v2, v3; };
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<Face> faces;
};

// ---------------------------------------------------------------------------
// JSON (объекты, массивы, строки, числа, true/false/null)
// ---------------------------------------------------------------------------
struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    const Json* find(const std::string& key) const {
        for (const auto& kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    bool has(const std::string& key) const { return find(key) != nullptr; }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}
    Json parse() {
        Json v = value();
        skip();
        if (i_ < s_.size()) throw std::runtime_error("лишние символы в JSON");
        return v;
    }

private:
    const std::string& s_;
    size_t i_ = 0;
    void skip() {
        while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_;
    }
    char peek() { skip(); return i_ < s_.size() ? s_[i_] : 0; }
    char get() { skip(); if (i_ >= s_.size()) throw std::runtime_error("неожиданный конец JSON"); return s_[i_++]; }
    Json value() {
        char c = peek();
        if (c == '{') return object();
        if (c == '[') return array();
        if (c == '"') { Json j; j.type = Json::Str; j.str = string(); return j; }
        if (c == 't' || c == 'f') return boolean();
        if (c == 'n') { literal("null"); Json j; j.type = Json::Null; return j; }
        if (c == '-' || (c >= '0' && c <= '9')) return number();
        throw std::runtime_error(std::string("неожиданный символ в JSON: ") + c);
    }
    Json object() {
        get();
        Json j; j.type = Json::Obj;
        if (peek() == '}') { get(); return j; }
        while (true) {
            if (peek() != '"') throw std::runtime_error("ожидалось имя поля");
            std::string key = string();
            if (get() != ':') throw std::runtime_error("ожидалось двоеточие");
            j.obj.push_back({key, value()});
            char c = get();
            if (c == '}') break;
            if (c != ',') throw std::runtime_error("ожидалась запятая в объекте");
        }
        return j;
    }
    Json array() {
        get();
        Json j; j.type = Json::Arr;
        if (peek() == ']') { get(); return j; }
        while (true) {
            j.arr.push_back(value());
            char c = get();
            if (c == ']') break;
            if (c != ',') throw std::runtime_error("ожидалась запятая в массиве");
        }
        return j;
    }
    std::string string() {
        if (get() != '"') throw std::runtime_error("ожидалась строка");
        std::string out;
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '"') return out;
            if (c == '\\') {
                if (i_ >= s_.size()) throw std::runtime_error("обрыв строки");
                char e = s_[i_++];
                if (e == '"' || e == '\\' || e == '/') out.push_back(e);
                else if (e == 'n') out.push_back('\n');
                else if (e == 't') out.push_back('\t');
                else if (e == 'r') out.push_back('\r');
                else throw std::runtime_error("неизвестная escape-последовательность");
            } else out.push_back(c);
        }
        throw std::runtime_error("незакрытая строка");
    }
    Json boolean() {
        if (peek() == 't') { literal("true"); Json j; j.type = Json::Bool; j.b = true; return j; }
        literal("false"); Json j; j.type = Json::Bool; j.b = false; return j;
    }
    void literal(const char* lit) {
        for (const char* p = lit; *p; ++p) {
            if (get() != *p) throw std::runtime_error(std::string("ожидалось ") + lit);
        }
    }
    Json number() {
        skip();
        size_t start = i_;
        if (s_[i_] == '-') ++i_;
        while (i_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[i_])) || s_[i_] == '.' ||
                                  s_[i_] == 'e' || s_[i_] == 'E' || s_[i_] == '+' || s_[i_] == '-'))
            ++i_;
        Json j; j.type = Json::Num; j.num = std::stod(s_.substr(start, i_ - start));
        return j;
    }
};

static Json loadJsonFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("не удалось открыть конфиг: " + path);
    std::stringstream buf; buf << in.rdbuf();
    return JsonParser(buf.str()).parse();
}
static const Json& need(const Json& j, const std::string& key) {
    const Json* p = j.find(key);
    if (!p) throw std::runtime_error("в конфиге нет поля \"" + key + "\"");
    return *p;
}
static std::string jstr(const Json& j, const std::string& key, const std::string& def) {
    const Json* p = j.find(key);
    if (!p) return def;
    if (p->type != Json::Str) throw std::runtime_error("поле \"" + key + "\" должно быть строкой");
    return p->str;
}
static double jnum(const Json& j, const std::string& key, double def) {
    const Json* p = j.find(key);
    if (!p) return def;
    if (p->type != Json::Num) throw std::runtime_error("поле \"" + key + "\" должно быть числом");
    return p->num;
}
static bool jbool(const Json& j, const std::string& key, bool def) {
    const Json* p = j.find(key);
    if (!p) return def;
    if (p->type != Json::Bool) throw std::runtime_error("поле \"" + key + "\" должно быть true/false");
    return p->b;
}
static Vec3 jvec3(const Json& j, const std::string& key, Vec3 def) {
    const Json* p = j.find(key);
    if (!p) return def;
    if (p->type != Json::Arr || p->arr.size() != 3) throw std::runtime_error("поле \"" + key + "\" должно быть массивом из 3 чисел");
    Vec3 v;
    double* c[3] = {&v.x, &v.y, &v.z};
    for (int i = 0; i < 3; ++i) {
        if (p->arr[i].type != Json::Num) throw std::runtime_error("в \"" + key + "\" ожидались числа");
        *c[i] = p->arr[i].num;
    }
    return v;
}

struct Config {
    std::string inputFile, outputFile, format, imageFile, depthPreview, model;
    double ka = 0.15, kd = 0.85, ks = 0.35, shininess = 32, roughness = 0.35, f0 = 0.04;
    double intensity = 1.0, fovDeg = 38, distanceScale = 2.6;
    Vec3 albedo{0.78, 0.72, 0.66};
    Vec3 ambient{0.18, 0.18, 0.20};
    Vec3 lightDir{0.35, 0.75, 0.55};
    Vec3 lightColor{1, 1, 1};
    Vec3 eye{0, 0, 0}, target{0, 0, 0}, up{0, 1, 0}, eyeOffset{0.15, 0.40, 1.0};
    bool autoCamera = true;
    int width = 960, height = 720;
};

static std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static Config loadConfig(const Json& root) {
    Config c;
    const Json& in = need(root, "input");
    const Json& out = need(root, "output");
    c.inputFile = need(in, "file_name").str;
    c.outputFile = need(out, "file_name").str;
    c.format = lower(need(out, "format").str);
    c.imageFile = jstr(out, "image", "render.bmp");
    c.depthPreview = jstr(out, "depth_preview", "");
    if (c.format != "obj" && c.format != "stl" && c.format != "ply")
        throw std::runtime_error("format должен быть obj, stl или ply");

    const Json& rm = need(root, "reflection_model");
    c.model = lower(need(rm, "type").str);
    if (c.model == "phong-blinn" || c.model == "blinn-phong" || c.model == "phong_blinn") c.model = "blinn";
    if (c.model == "torrance-sparrow" || c.model == "cook-torrance" || c.model == "torrance_sparrow") c.model = "torrance";
    if (c.model != "lambert" && c.model != "blinn" && c.model != "torrance")
        throw std::runtime_error("reflection_model.type: lambert, blinn или torrance");
    c.ka = jnum(rm, "ka", c.ka);
    c.kd = jnum(rm, "kd", c.kd);
    c.ks = jnum(rm, "ks", c.ks);
    c.shininess = jnum(rm, "shininess", c.shininess);
    c.roughness = jnum(rm, "roughness", c.roughness);
    c.f0 = jnum(rm, "f0", c.f0);
    c.albedo = jvec3(rm, "albedo", c.albedo);
    c.ambient = jvec3(rm, "ambient", c.ambient);

    if (root.has("light")) {
        const Json& L = *root.find("light");
        c.lightDir = jvec3(L, "direction", c.lightDir);
        c.lightColor = jvec3(L, "color", c.lightColor);
        c.intensity = jnum(L, "intensity", c.intensity);
    }
    if (root.has("camera")) {
        const Json& cam = *root.find("camera");
        c.autoCamera = lower(jstr(cam, "mode", "auto")) != "manual";
        c.fovDeg = jnum(cam, "fov_deg", c.fovDeg);
        c.distanceScale = jnum(cam, "distance_scale", c.distanceScale);
        c.width = static_cast<int>(jnum(cam, "width", c.width));
        c.height = static_cast<int>(jnum(cam, "height", c.height));
        c.eye = jvec3(cam, "eye", c.eye);
        c.target = jvec3(cam, "target", c.target);
        c.up = jvec3(cam, "up", c.up);
        c.eyeOffset = jvec3(cam, "eye_offset", c.eyeOffset);
    }
    if (c.width < 8 || c.height < 8) throw std::runtime_error("слишком маленький размер изображения");
    return c;
}

// ---------------------------------------------------------------------------
// Чтение карты глубины и триангуляция — та же логика, что в ЛР3
// ---------------------------------------------------------------------------
static bool readDepthFile(const std::string& path, DepthMemory& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamsize size = f.tellg();
    f.seekg(0);
    std::vector<char> raw(static_cast<size_t>(size));
    if (!f.read(raw.data(), size)) return false;

    for (int variant = 0; variant < 3; ++variant) {
        long long h = 0, w = 0;
        size_t hdr = 0;
        if (variant == 0 && size >= 16) {
            double a, b;
            std::memcpy(&a, raw.data(), 8);
            std::memcpy(&b, raw.data() + 8, 8);
            if (!(a >= 1 && b >= 1 && a == std::floor(a) && b == std::floor(b) && a < 1e7 && b < 1e7)) continue;
            h = (long long)a; w = (long long)b; hdr = 16;
        } else if (variant == 1 && size >= 8) {
            int32_t a, b;
            std::memcpy(&a, raw.data(), 4);
            std::memcpy(&b, raw.data() + 4, 4);
            h = a; w = b; hdr = 8;
        } else if (variant == 2 && size >= 16) {
            int64_t a, b;
            std::memcpy(&a, raw.data(), 8);
            std::memcpy(&b, raw.data() + 8, 8);
            h = a; w = b; hdr = 16;
        } else continue;
        if (h <= 0 || w <= 0 || h > 100000 || w > 100000) continue;
        if ((long long)size != (long long)hdr + h * w * 8) continue;
        out.height = (int)h;
        out.width = (int)w;
        out.data.resize(static_cast<size_t>(h * w));
        std::memcpy(out.data.data(), raw.data() + hdr, static_cast<size_t>(h * w) * 8);
        return true;
    }
    return false;
}

static bool validDepth(double z) { return z != 0.0 && std::isfinite(z); }

static Mesh triangulate(const DepthMemory& d) {
    const int H = d.height, W = d.width;
    Mesh m;
    std::vector<int> index(static_cast<size_t>(H * W), -1);
    for (int i = 0; i < H; ++i)
        for (int j = 0; j < W; ++j) {
            double z = d.data[static_cast<size_t>(i) * W + j];
            if (!validDepth(z)) continue;
            index[static_cast<size_t>(i) * W + j] = static_cast<int>(m.vertices.size());
            m.vertices.push_back({Vec3{(double)j, (double)(H - 1 - i), -z}, {}});
        }
    auto add = [&](int p, int q, int r) { m.faces.push_back({p, q, r}); };
    for (int i = 0; i < H - 1; ++i)
        for (int j = 0; j < W - 1; ++j) {
            int a = index[static_cast<size_t>(i) * W + j];
            int b = index[static_cast<size_t>(i) * W + j + 1];
            int c = index[static_cast<size_t>(i + 1) * W + j];
            int dd = index[static_cast<size_t>(i + 1) * W + j + 1];
            int cnt = (a >= 0) + (b >= 0) + (c >= 0) + (dd >= 0);
            if (cnt == 4) {
                double za = m.vertices[a].p.z, zb = m.vertices[b].p.z;
                double zc = m.vertices[c].p.z, zd = m.vertices[dd].p.z;
                if (std::fabs(za - zd) <= std::fabs(zb - zc)) {
                    add(a, c, dd); add(a, dd, b);
                } else {
                    add(a, c, b); add(b, c, dd);
                }
            } else if (cnt == 3) {
                if (dd < 0) add(a, c, b);
                else if (a < 0) add(b, c, dd);
                else if (b < 0) add(a, c, dd);
                else add(a, dd, b);
            }
        }
    return m;
}

// Нормаль треугольника и среднее по смежным граням в вершине (для гладкого освещения).
static void computeNormals(Mesh& m) {
    for (Vertex& v : m.vertices) v.n = {0, 0, 0};
    for (const Face& f : m.faces) {
        Vec3 n = cross(m.vertices[f.v2].p - m.vertices[f.v1].p, m.vertices[f.v3].p - m.vertices[f.v1].p);
        m.vertices[f.v1].n = m.vertices[f.v1].n + n;
        m.vertices[f.v2].n = m.vertices[f.v2].n + n;
        m.vertices[f.v3].n = m.vertices[f.v3].n + n;
    }
    for (Vertex& v : m.vertices) v.n = normalize(v.n);
}

// ---------------------------------------------------------------------------
// Экспорт оболочки
// ---------------------------------------------------------------------------
static std::string objectName(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string base = path.substr(slash == std::string::npos ? 0 : slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return base.empty() ? "depth" : base;
}

static bool exportObj(const Mesh& m, const std::string& path) {
    std::ofstream f(path);
    if (!f) return false;
    f << "# Wavefront OBJ, LR4\n";
    f << "o " << objectName(path) << "\n";
    for (const Vertex& v : m.vertices) {
        f << "v " << v.p.x << " " << v.p.y << " " << v.p.z << "\n";
        f << "vn " << v.n.x << " " << v.n.y << " " << v.n.z << "\n";
    }
    for (const Face& t : m.faces)
        f << "f " << t.v1 + 1 << "//" << t.v1 + 1 << " "
          << t.v2 + 1 << "//" << t.v2 + 1 << " "
          << t.v3 + 1 << "//" << t.v3 + 1 << "\n";
    return true;
}

static bool exportStl(const Mesh& m, const std::string& path) {
    std::ofstream f(path);
    if (!f) return false;
    f << "solid " << objectName(path) << "\n";
    for (const Face& t : m.faces) {
        const Vec3& a = m.vertices[t.v1].p;
        const Vec3& b = m.vertices[t.v2].p;
        const Vec3& c = m.vertices[t.v3].p;
        Vec3 n = normalize(cross(b - a, c - a));
        f << "  facet normal " << n.x << " " << n.y << " " << n.z << "\n";
        f << "    outer loop\n";
        f << "      vertex " << a.x << " " << a.y << " " << a.z << "\n";
        f << "      vertex " << b.x << " " << b.y << " " << b.z << "\n";
        f << "      vertex " << c.x << " " << c.y << " " << c.z << "\n";
        f << "    endloop\n  endfacet\n";
    }
    f << "endsolid " << objectName(path) << "\n";
    return true;
}

static bool exportPly(const Mesh& m, const std::string& path) {
    std::ofstream f(path);
    if (!f) return false;
    f << "ply\nformat ascii 1.0\n";
    f << "element vertex " << m.vertices.size() << "\n";
    f << "property float x\nproperty float y\nproperty float z\n";
    f << "property float nx\nproperty float ny\nproperty float nz\n";
    f << "element face " << m.faces.size() << "\n";
    f << "property list uchar int vertex_indices\nend_header\n";
    for (const Vertex& v : m.vertices)
        f << v.p.x << " " << v.p.y << " " << v.p.z << " " << v.n.x << " " << v.n.y << " " << v.n.z << "\n";
    for (const Face& t : m.faces)
        f << "3 " << t.v1 << " " << t.v2 << " " << t.v3 << "\n";
    return true;
}

static bool exportMesh(const Mesh& m, const Config& c) {
    if (c.format == "obj") return exportObj(m, c.outputFile);
    if (c.format == "stl") return exportStl(m, c.outputFile);
    return exportPly(m, c.outputFile);
}

// ---------------------------------------------------------------------------
// Модели отражения. L — направление на источник (параллельные лучи).
// ---------------------------------------------------------------------------
static Vec3 shade(const Vec3& P, const Vec3& N, const Config& c) {
    Vec3 n = normalize(N);
    Vec3 l = normalize(c.lightDir);
    Vec3 v = normalize(c.eye - P);
    double ndotl = std::max(0.0, dot(n, l));
    Vec3 color = (c.albedo * c.ambient) * c.ka + (c.albedo * c.lightColor) * (c.kd * ndotl * c.intensity);

    if (c.model == "blinn" && ndotl > 0) {
        Vec3 h = normalize(l + v);
        double spec = c.ks * std::pow(std::max(0.0, dot(n, h)), c.shininess);
        color = color + c.lightColor * (spec * c.intensity);
    } else if (c.model == "torrance" && ndotl > 0) {
        Vec3 h = normalize(l + v);
        double ndotv = std::max(1e-5, dot(n, v));
        double ndoth = std::max(0.0, dot(n, h));
        double vdoth = std::max(1e-5, dot(v, h));
        double alpha = std::acos(std::min(1.0, ndoth));
        double cosA = std::cos(alpha);
        double m = std::max(0.04, c.roughness);
        double D = 0;
        if (cosA > 1e-4) {
            double tanA = std::tan(alpha);
            D = std::exp(-(tanA * tanA) / (m * m)) / (kPi * m * m * std::pow(cosA, 4.0));
        }
        double G = std::min(1.0, std::min(2.0 * ndoth * ndotv / vdoth, 2.0 * ndoth * ndotl / vdoth));
        double F = c.f0 + (1.0 - c.f0) * std::pow(1.0 - vdoth, 5.0);
        double spec = c.ks * D * G * F / (4.0 * ndotl * ndotv);
        color = color + c.lightColor * (spec * ndotl * c.intensity);
    }
    return clamp01(color);
}

static void colormap(double t, Vec3& c) {
    t = clamp01(t);
    auto ch = [](double v) { return clamp01(v); };
    c.x = ch(1.5 - std::fabs(4 * t - 3));
    c.y = ch(1.5 - std::fabs(4 * t - 2));
    c.z = ch(1.5 - std::fabs(4 * t - 1));
}

struct ScreenVert { Vec3 world, normal; double sx, sy, invz; };

static void fitCamera(Config& c, const Mesh& m) {
    Vec3 mn{1e300, 1e300, 1e300}, mx{-1e300, -1e300, -1e300};
    for (const Vertex& v : m.vertices) {
        mn.x = std::min(mn.x, v.p.x); mn.y = std::min(mn.y, v.p.y); mn.z = std::min(mn.z, v.p.z);
        mx.x = std::max(mx.x, v.p.x); mx.y = std::max(mx.y, v.p.y); mx.z = std::max(mx.z, v.p.z);
    }
    Vec3 center = (mn + mx) * 0.5;
    double size = std::max(mx.x - mn.x, std::max(mx.y - mn.y, std::max(mx.z - mn.z, 1e-6)));
    if (!c.autoCamera) return;
    c.target = center;
    c.eye = center + normalize(c.eyeOffset) * (size * c.distanceScale);
    c.up = {0, 1, 0};
}

static bool writeBmp(const std::string& path, int w, int h, const std::vector<unsigned char>& rgb) {
    const int row = (w * 3 + 3) & ~3;
    const int dataSize = row * h;
    const int fileSize = 54 + dataSize;
    std::vector<unsigned char> file(static_cast<size_t>(fileSize), 0);
    auto u32 = [&](int o, uint32_t v) {
        file[o] = (unsigned char)v; file[o + 1] = (unsigned char)(v >> 8);
        file[o + 2] = (unsigned char)(v >> 16); file[o + 3] = (unsigned char)(v >> 24);
    };
    auto u16 = [&](int o, uint16_t v) { file[o] = (unsigned char)v; file[o + 1] = (unsigned char)(v >> 8); };
    file[0] = 'B'; file[1] = 'M';
    u32(2, fileSize); u32(10, 54); u32(14, 40); u32(18, w); u32(22, h);
    u16(26, 1); u16(28, 24);
    for (int y = 0; y < h; ++y) {
        int dst = 54 + y * row;
        int src = (h - 1 - y) * w * 3;
        for (int x = 0; x < w; ++x) {
            file[dst + x * 3 + 0] = rgb[src + x * 3 + 2];
            file[dst + x * 3 + 1] = rgb[src + x * 3 + 1];
            file[dst + x * 3 + 2] = rgb[src + x * 3 + 0];
        }
    }
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<char*>(file.data()), file.size());
    return static_cast<bool>(out);
}

static bool renderImage(const Mesh& m, Config& c) {
    fitCamera(c, m);
    Vec3 forward = normalize(c.target - c.eye);
    Vec3 right = normalize(cross(forward, c.up));
    Vec3 up = cross(right, forward);
    double aspect = (double)c.width / c.height;
    double tany = std::tan(c.fovDeg * 0.5 * kPi / 180.0);

    std::vector<ScreenVert> sv(m.vertices.size());
    double zmin = 1e300, zmax = -1e300;
    for (size_t i = 0; i < m.vertices.size(); ++i) {
        Vec3 d = m.vertices[i].p - c.eye;
        double z = dot(d, forward);
        double x = dot(d, right);
        double y = dot(d, up);
        sv[i].world = m.vertices[i].p;
        sv[i].normal = m.vertices[i].n;
        sv[i].invz = (z > 1e-6) ? 1.0 / z : 0;
        double ndcX = (z > 1e-6) ? (x / z) / (tany * aspect) : 0;
        double ndcY = (z > 1e-6) ? (y / z) / tany : 0;
        sv[i].sx = (ndcX * 0.5 + 0.5) * c.width;
        sv[i].sy = (1.0 - (ndcY * 0.5 + 0.5)) * c.height;
        if (z > 1e-6) { zmin = std::min(zmin, z); zmax = std::max(zmax, z); }
    }
    double zspan = (zmax > zmin) ? (zmax - zmin) : 1;

    std::vector<unsigned char> rgb(static_cast<size_t>(c.width * c.height * 3), 0);
    std::vector<unsigned char> depthRgb;
    if (!c.depthPreview.empty()) depthRgb.assign(rgb.size(), 0);
    for (int i = 0; i < c.width * c.height * 3; i += 3) { rgb[i] = 22; rgb[i + 1] = 22; rgb[i + 2] = 26; }
    if (!depthRgb.empty()) depthRgb = rgb;
    std::vector<float> zbuf(static_cast<size_t>(c.width * c.height), 0.f);

    auto edge = [](double ax, double ay, double bx, double by, double px, double py) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };

    long long drawn = 0;
    for (const Face& f : m.faces) {
        const ScreenVert& a = sv[f.v1];
        const ScreenVert& b = sv[f.v2];
        const ScreenVert& cc = sv[f.v3];
        if (a.invz <= 0 || b.invz <= 0 || cc.invz <= 0) continue;
        Vec3 gn = cross(b.world - a.world, cc.world - a.world);
        if (dot(gn, c.eye - a.world) <= 0) continue;

        double area = edge(a.sx, a.sy, b.sx, b.sy, cc.sx, cc.sy);
        if (std::fabs(area) < 1e-8) continue;
        int minx = std::max(0, (int)std::floor(std::min(a.sx, std::min(b.sx, cc.sx))));
        int maxx = std::min(c.width - 1, (int)std::ceil(std::max(a.sx, std::max(b.sx, cc.sx))));
        int miny = std::max(0, (int)std::floor(std::min(a.sy, std::min(b.sy, cc.sy))));
        int maxy = std::min(c.height - 1, (int)std::ceil(std::max(a.sy, std::max(b.sy, cc.sy))));
        ++drawn;
        for (int y = miny; y <= maxy; ++y) {
            for (int x = minx; x <= maxx; ++x) {
                double px = x + 0.5, py = y + 0.5;
                double a0 = edge(b.sx, b.sy, cc.sx, cc.sy, px, py);
                double a1 = edge(cc.sx, cc.sy, a.sx, a.sy, px, py);
                double a2 = edge(a.sx, a.sy, b.sx, b.sy, px, py);
                if ((a0 >= 0 && a1 >= 0 && a2 >= 0) || (a0 <= 0 && a1 <= 0 && a2 <= 0)) {
                    /* inside, including edges */
                } else continue;
                double b0 = a0 / area, b1 = a1 / area, b2 = a2 / area;
                double iz = b0 * a.invz + b1 * b.invz + b2 * cc.invz;
                size_t pix = static_cast<size_t>(y * c.width + x);
                if (iz <= zbuf[pix]) continue;
                zbuf[pix] = (float)iz;
                Vec3 P = (a.world * (b0 * a.invz) + b.world * (b1 * b.invz) + cc.world * (b2 * cc.invz)) * (1.0 / iz);
                Vec3 N = a.normal * (b0 * a.invz) + b.normal * (b1 * b.invz) + cc.normal * (b2 * cc.invz);
                Vec3 col = shade(P, N, c);
                rgb[pix * 3 + 0] = (unsigned char)std::lround(col.x * 255);
                rgb[pix * 3 + 1] = (unsigned char)std::lround(col.y * 255);
                rgb[pix * 3 + 2] = (unsigned char)std::lround(col.z * 255);
                if (!depthRgb.empty()) {
                    double t = (1.0 / iz - zmin) / zspan;
                    Vec3 dc; colormap(1.0 - t, dc);
                    depthRgb[pix * 3] = (unsigned char)std::lround(dc.x * 255);
                    depthRgb[pix * 3 + 1] = (unsigned char)std::lround(dc.y * 255);
                    depthRgb[pix * 3 + 2] = (unsigned char)std::lround(dc.z * 255);
                }
            }
        }
    }
    std::cout << "Камера eye=(" << c.eye.x << ", " << c.eye.y << ", " << c.eye.z
              << ") target=(" << c.target.x << ", " << c.target.y << ", " << c.target.z << ")\n";
    std::cout << "Растеризовано треугольников: " << drawn << ", модель: " << c.model << "\n";
    if (!c.depthPreview.empty() && !writeBmp(c.depthPreview, c.width, c.height, depthRgb)) return false;
    return writeBmp(c.imageFile, c.width, c.height, rgb);
}

// ---------------------------------------------------------------------------
// Окно OpenGL — проверка оболочки, рисуем только из памяти сетки
// ---------------------------------------------------------------------------
#ifndef NO_GL
struct ViewState { double rx = 20, ry = -25, dist = 1, lx = 0, ly = 0, def = 1; bool drag = false; };
static ViewState g_view;
static void onButton(GLFWwindow* w, int button, int action, int) {
    if (button == GLFW_MOUSE_BUTTON_LEFT) { g_view.drag = action == GLFW_PRESS; glfwGetCursorPos(w, &g_view.lx, &g_view.ly); }
}
static void onMove(GLFWwindow*, double x, double y) {
    if (g_view.drag) { g_view.ry += (x - g_view.lx) * 0.4; g_view.rx += (y - g_view.ly) * 0.4; }
    g_view.lx = x; g_view.ly = y;
}
static void onScroll(GLFWwindow*, double, double dy) { g_view.dist *= dy > 0 ? 0.9 : 1.1; }
static void onKey(GLFWwindow* w, int key, int, int action, int) {
    if (action != GLFW_PRESS) return;
    if (key == GLFW_KEY_ESCAPE) glfwSetWindowShouldClose(w, GLFW_TRUE);
    else if (key == GLFW_KEY_R) { g_view.rx = 20; g_view.ry = -25; g_view.dist = g_view.def; }
}
static void visualize(const Mesh& m, const std::string& title) {
    if (m.vertices.empty() || !glfwInit()) return;
    GLFWwindow* win = glfwCreateWindow(900, 700, title.c_str(), nullptr, nullptr);
    if (!win) { glfwTerminate(); return; }
    glfwMakeContextCurrent(win);
    Vec3 mn{1e300, 1e300, 1e300}, mx{-1e300, -1e300, -1e300};
    for (const Vertex& v : m.vertices) {
        mn.x = std::min(mn.x, v.p.x); mn.y = std::min(mn.y, v.p.y); mn.z = std::min(mn.z, v.p.z);
        mx.x = std::max(mx.x, v.p.x); mx.y = std::max(mx.y, v.p.y); mx.z = std::max(mx.z, v.p.z);
    }
    Vec3 center = (mn + mx) * 0.5;
    double size = std::max(mx.x - mn.x, std::max(mx.y - mn.y, std::max(mx.z - mn.z, 1.0)));
    double zspan = std::max(mx.z - mn.z, 1e-9);
    g_view.dist = g_view.def = size * 2.2;
    GLuint list = glGenLists(1);
    glNewList(list, GL_COMPILE);
    glBegin(GL_TRIANGLES);
    for (const Face& f : m.faces) {
        const int idx[3] = {f.v1, f.v2, f.v3};
        for (int k = 0; k < 3; ++k) {
            const Vertex& v = m.vertices[idx[k]];
            Vec3 col; colormap((v.p.z - mn.z) / zspan, col);
            glColor3d(col.x, col.y, col.z);
            glVertex3d(v.p.x, v.p.y, v.p.z);
        }
    }
    glEnd();
    glEndList();
    glfwSetMouseButtonCallback(win, onButton);
    glfwSetCursorPosCallback(win, onMove);
    glfwSetScrollCallback(win, onScroll);
    glfwSetKeyCallback(win, onKey);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0.12f, 0.12f, 0.14f, 1.f);
    while (!glfwWindowShouldClose(win)) {
        int fw, fh; glfwGetFramebufferSize(win, &fw, &fh); if (fh < 1) fh = 1;
        glViewport(0, 0, fw, fh);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glMatrixMode(GL_PROJECTION); glLoadIdentity();
        double nearP = size * 0.05, farP = size * 50, top = nearP * std::tan(22.5 * kPi / 180.0);
        double asp = (double)fw / fh;
        glFrustum(-top * asp, top * asp, -top, top, nearP, farP);
        glMatrixMode(GL_MODELVIEW); glLoadIdentity();
        glTranslated(0, 0, -g_view.dist);
        glRotated(g_view.rx, 1, 0, 0);
        glRotated(g_view.ry, 0, 1, 0);
        glTranslated(-center.x, -center.y, -center.z);
        glCallList(list);
        glfwSwapBuffers(win);
        glfwPollEvents();
    }
    glfwDestroyWindow(win);
    glfwTerminate();
}
#else
static void visualize(const Mesh&, const std::string&) {}
#endif

int main(int argc, char** argv) {
    std::string cfgPath = "config.json";
    bool view = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--view") view = true;
        else cfgPath = a;
    }
    try {
        Config cfg = loadConfig(loadJsonFile(cfgPath));
        DepthMemory depth;
        if (!readDepthFile(cfg.inputFile, depth)) {
            std::cerr << "Не удалось прочитать карту глубины: " << cfg.inputFile << "\n";
            return 2;
        }
        std::cout << "Прочитано: Height=" << depth.height << ", Width=" << depth.width << "\n";
        Mesh mesh = triangulate(depth);
        computeNormals(mesh);
        std::cout << "Триангуляция: вершин " << mesh.vertices.size() << ", треугольников " << mesh.faces.size() << "\n";
        if (!exportMesh(mesh, cfg)) { std::cerr << "Ошибка записи " << cfg.outputFile << "\n"; return 3; }
        std::cout << "Записан " << cfg.format << ": " << cfg.outputFile << "\n";
        if (!renderImage(mesh, cfg)) { std::cerr << "Ошибка записи изображения\n"; return 4; }
        std::cout << "Записан BMP: " << cfg.imageFile << "\n";
        if (view) visualize(mesh, "LR4 " + objectName(cfg.inputFile));
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    return 0;
}
