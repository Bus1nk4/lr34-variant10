// ЛР3 «Конвертация карты глубины», вариант 10: C++, формат .obj (ASCII).
//
// Конвейер:
//   файл .dat --readDepthFile--> DepthMemory (память 1: сетка глубин)
//             --triangulate----> MeshMemory  (память 2: вершины + треугольники)
//             --visualize------> окно OpenGL (рисуем ТОЛЬКО из памяти 2)
//             --exportObj------> файл .obj   (пишем ТОЛЬКО из памяти 2)
//
// Сборка (нужны GLFW и OpenGL):
//   Linux:   g++ -std=c++17 -O2 depth_to_obj.cpp -o depth_to_obj -lglfw -lGL
//   Windows (MinGW):  g++ -std=c++17 -O2 depth_to_obj.cpp -o depth_to_obj.exe -lglfw3 -lopengl32 -lgdi32
//   Windows (Visual Studio): добавить include/lib GLFW, подключить glfw3.lib, opengl32.lib
//   Без окна (только конвертация): добавить -DNO_GL, библиотеки не нужны.
//
// Запуск:  depth_to_obj DepthMap_10.dat [out.obj]

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifndef NO_GL
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
#include <GLFW/glfw3.h>   // подключает OpenGL (gl.h)
#endif

// ---------------------------------------------------------------------------
// Структуры данных в памяти
// ---------------------------------------------------------------------------
struct DepthMemory {                 // память 1: карта глубины как в файле
    int height = 0;                  // число строк
    int width = 0;                   // элементов в строке
    std::vector<double> data;        // плоский массив Height*Width, построчно
};

struct Vertex { double x, y, z; };
struct Face   { int v1, v2, v3; };   // индексы вершин (с нуля)

struct MeshMemory {                  // память 2: оболочка, не зависит от формата
    std::vector<Vertex> vertices;
    std::vector<Face> faces;
};

// ---------------------------------------------------------------------------
// 1. Чтение (только чтение, без обработки)
// ---------------------------------------------------------------------------
// Файл: Height, Width, затем Height*Width значений double (64 бита).
// Тип заголовка в методичке не указан; для данных варианта 10 это double
// (480, 640). На случай int32/int64 размер файла проверяется для всех трёх.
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
        if (variant == 0 && size >= 16) {                  // double, double
            double a, b;
            std::memcpy(&a, raw.data(), 8);
            std::memcpy(&b, raw.data() + 8, 8);
            if (!(a >= 1 && b >= 1 && a == std::floor(a) && b == std::floor(b) &&
                  a < 1e7 && b < 1e7)) continue;
            h = (long long)a; w = (long long)b; hdr = 16;
        } else if (variant == 1 && size >= 8) {            // int32, int32
            int32_t a, b;
            std::memcpy(&a, raw.data(), 4);
            std::memcpy(&b, raw.data() + 4, 4);
            h = a; w = b; hdr = 8;
        } else if (variant == 2 && size >= 16) {           // int64, int64
            int64_t a, b;
            std::memcpy(&a, raw.data(), 8);
            std::memcpy(&b, raw.data() + 8, 8);
            h = a; w = b; hdr = 16;
        } else continue;

        if (h <= 0 || w <= 0 || h > 100000 || w > 100000) continue;
        if ((long long)size != (long long)hdr + h * w * 8) continue;

        out.height = (int)h;
        out.width = (int)w;
        out.data.resize((size_t)(h * w));
        std::memcpy(out.data.data(), raw.data() + hdr, (size_t)(h * w) * 8);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// 2. Триангуляция: память 1 -> память 2 (одна логика для любого формата)
// ---------------------------------------------------------------------------
// Вершина = пиксель с ненулевой глубиной: (x, y, z) = (j, H-1-i, -depth).
// Ячейка 2x2:   a---b     a=(i,j)    b=(i,j+1)
//               | \ |     c=(i+1,j)  d=(i+1,j+1)
//               c---d
//   4 корректных угла -> 2 треугольника, диагональ (a-d или b-c) выбирается
//                        по меньшему перепаду глубины;
//   3 угла            -> 1 треугольник;
//   0..2 угла         -> ячейка пропускается.
// Обход вершин — против часовой стрелки при взгляде с +Z (нормаль к камере).
static bool validDepth(double z) { return z != 0.0 && std::isfinite(z); }

static MeshMemory triangulate(const DepthMemory& d, double maxJump /*<0: выкл.*/) {
    const int H = d.height, W = d.width;
    MeshMemory m;
    std::vector<int> index((size_t)H * W, -1);   // пиксель -> номер вершины

    // проход 1: вершины
    for (int i = 0; i < H; ++i)
        for (int j = 0; j < W; ++j) {
            double z = d.data[(size_t)i * W + j];
            if (validDepth(z)) {
                index[(size_t)i * W + j] = (int)m.vertices.size();
                m.vertices.push_back({(double)j, (double)(H - 1 - i), -z});
            }
        }

    auto add = [&](int p, int q, int r) {
        if (maxJump >= 0.0) {
            double z1 = m.vertices[p].z, z2 = m.vertices[q].z, z3 = m.vertices[r].z;
            double mx = std::fmax(z1, std::fmax(z2, z3));
            double mn = std::fmin(z1, std::fmin(z2, z3));
            if (mx - mn > maxJump) return;
        }
        m.faces.push_back({p, q, r});
    };

    // проход 2: ячейки
    for (int i = 0; i < H - 1; ++i)
        for (int j = 0; j < W - 1; ++j) {
            int a = index[(size_t)i * W + j];
            int b = index[(size_t)i * W + j + 1];
            int c = index[(size_t)(i + 1) * W + j];
            int dd = index[(size_t)(i + 1) * W + j + 1];
            int cnt = (a >= 0) + (b >= 0) + (c >= 0) + (dd >= 0);

            if (cnt == 4) {
                double za = m.vertices[a].z, zb = m.vertices[b].z;
                double zc = m.vertices[c].z, zd = m.vertices[dd].z;
                if (std::fabs(za - zd) <= std::fabs(zb - zc)) {   // диагональ a-d
                    add(a, c, dd);
                    add(a, dd, b);
                } else {                                          // диагональ b-c
                    add(a, c, b);
                    add(b, c, dd);
                }
            } else if (cnt == 3) {
                if (dd < 0)      add(a, c, b);
                else if (a < 0)  add(b, c, dd);
                else if (b < 0)  add(a, c, dd);
                else             add(a, dd, b);                   // c < 0
            }
        }
    return m;
}

// ---------------------------------------------------------------------------
// 3. Экспорт .obj (ASCII) — из памяти 2
// ---------------------------------------------------------------------------
// v x y z  — вершина;  f i j k — грань (индексы с 1, против часовой стрелки).
static bool exportObj(const MeshMemory& m, const std::string& path,
                      const std::string& name) {
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return false;
    std::fprintf(f, "# Wavefront OBJ, LR3 depth map converter\n");
    std::fprintf(f, "# vertices: %zu, triangles: %zu\n", m.vertices.size(), m.faces.size());
    std::fprintf(f, "o %s\n", name.c_str());
    for (const Vertex& v : m.vertices)
        std::fprintf(f, "v %.6f %.6f %.6f\n", v.x, v.y, v.z);
    for (const Face& t : m.faces)
        std::fprintf(f, "f %d %d %d\n", t.v1 + 1, t.v2 + 1, t.v3 + 1);
    std::fclose(f);
    return true;
}

// ---------------------------------------------------------------------------
// 4. Визуализация OpenGL (GLFW, фиксированный конвейер) — из памяти 2
// ---------------------------------------------------------------------------
#ifndef NO_GL
static void colormap(double t, float& r, float& g, float& b) {
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    auto clamp01 = [](double v) { return (float)(v < 0 ? 0 : (v > 1 ? 1 : v)); };
    r = clamp01(1.5 - std::fabs(4 * t - 3));
    g = clamp01(1.5 - std::fabs(4 * t - 2));
    b = clamp01(1.5 - std::fabs(4 * t - 1));
}

struct ViewState {
    double rx = 0, ry = 0, dist = 1;
    double lx = 0, ly = 0;
    bool drag = false, wire = false;
    double defaultDist = 1;
};
static ViewState g_view;

static void onButton(GLFWwindow* w, int button, int action, int) {
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        g_view.drag = (action == GLFW_PRESS);
        glfwGetCursorPos(w, &g_view.lx, &g_view.ly);
    }
}
static void onMove(GLFWwindow*, double x, double y) {
    if (g_view.drag) {
        g_view.ry += (x - g_view.lx) * 0.4;
        g_view.rx += (y - g_view.ly) * 0.4;
    }
    g_view.lx = x; g_view.ly = y;
}
static void onScroll(GLFWwindow*, double, double dy) {
    g_view.dist *= (dy > 0) ? 0.9 : 1.1;
}
static void onKey(GLFWwindow* w, int key, int, int action, int) {
    if (action != GLFW_PRESS) return;
    if (key == GLFW_KEY_ESCAPE) glfwSetWindowShouldClose(w, GLFW_TRUE);
    else if (key == GLFW_KEY_W) g_view.wire = !g_view.wire;
    else if (key == GLFW_KEY_R) { g_view.rx = g_view.ry = 0; g_view.dist = g_view.defaultDist; }
}

static void visualize(const MeshMemory& m, const std::string& title) {
    if (m.vertices.empty()) { std::cout << "Сетка пуста.\n"; return; }
    if (!glfwInit()) { std::cerr << "glfwInit failed\n"; return; }
    GLFWwindow* win = glfwCreateWindow(900, 700, title.c_str(), nullptr, nullptr);
    if (!win) { glfwTerminate(); std::cerr << "Не удалось создать окно\n"; return; }
    glfwMakeContextCurrent(win);

    double mn[3] = {1e300, 1e300, 1e300}, mx[3] = {-1e300, -1e300, -1e300};
    for (const Vertex& v : m.vertices) {
        double c[3] = {v.x, v.y, v.z};
        for (int k = 0; k < 3; ++k) { mn[k] = std::fmin(mn[k], c[k]); mx[k] = std::fmax(mx[k], c[k]); }
    }
    double cx = (mn[0] + mx[0]) / 2, cy = (mn[1] + mx[1]) / 2, cz = (mn[2] + mx[2]) / 2;
    double size = std::fmax(std::fmax(mx[0] - mn[0], mx[1] - mn[1]), std::fmax(mx[2] - mn[2], 1e-9));
    double zspan = (mx[2] - mn[2]) > 0 ? (mx[2] - mn[2]) : 1.0;
    g_view.dist = g_view.defaultDist = size * 1.8;

    // список отображения: треугольники из памяти 2, цвет кодирует глубину
    GLuint list = glGenLists(1);
    glNewList(list, GL_COMPILE);
    glBegin(GL_TRIANGLES);
    for (const Face& f : m.faces) {
        const int idx[3] = {f.v1, f.v2, f.v3};
        for (int k = 0; k < 3; ++k) {
            const Vertex& v = m.vertices[idx[k]];
            float r, g, b;
            colormap((v.z - mn[2]) / zspan, r, g, b);
            glColor3f(r, g, b);
            glVertex3d(v.x, v.y, v.z);
        }
    }
    glEnd();
    glEndList();

    glfwSetMouseButtonCallback(win, onButton);
    glfwSetCursorPosCallback(win, onMove);
    glfwSetScrollCallback(win, onScroll);
    glfwSetKeyCallback(win, onKey);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0.12f, 0.12f, 0.14f, 1.0f);

    while (!glfwWindowShouldClose(win)) {
        int fw, fh;
        glfwGetFramebufferSize(win, &fw, &fh);
        if (fh < 1) fh = 1;
        glViewport(0, 0, fw, fh);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        double nearP = size * 0.05, farP = size * 50.0;
        double top = nearP * std::tan(22.5 * 3.14159265358979 / 180.0);
        double asp = (double)fw / fh;
        glFrustum(-top * asp, top * asp, -top, top, nearP, farP);

        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        glTranslated(0, 0, -g_view.dist);
        glRotated(g_view.rx, 1, 0, 0);
        glRotated(g_view.ry, 0, 1, 0);
        glTranslated(-cx, -cy, -cz);

        glPolygonMode(GL_FRONT_AND_BACK, g_view.wire ? GL_LINE : GL_FILL);
        glCallList(list);

        glfwSwapBuffers(win);
        glfwPollEvents();
    }
    glfwDestroyWindow(win);
    glfwTerminate();
}
#else
static void visualize(const MeshMemory&, const std::string&) {
    std::cout << "Визуализация отключена (сборка с -DNO_GL).\n";
}
#endif

// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    if (argc < 2) {
        std::cout << "Использование: " << argv[0] << " DepthMap_10.dat [out.obj] [--max-jump N]\n";
        return 1;
    }
    std::string in = argv[1], out;
    double maxJump = -1.0;
    for (int k = 2; k < argc; ++k) {
        if (std::strcmp(argv[k], "--max-jump") == 0 && k + 1 < argc) maxJump = std::atof(argv[++k]);
        else out = argv[k];
    }
    if (out.empty()) {
        size_t dot = in.find_last_of('.');
        out = (dot == std::string::npos ? in : in.substr(0, dot)) + ".obj";
    }

    DepthMemory depth;                                        // память 1
    if (!readDepthFile(in, depth)) {
        std::cerr << "Не удалось прочитать карту глубины: " << in << "\n";
        return 2;
    }
    std::cout << "Прочитано: Height=" << depth.height << ", Width=" << depth.width << "\n";

    MeshMemory mesh = triangulate(depth, maxJump);            // память 2
    std::cout << "Триангуляция: вершин " << mesh.vertices.size()
              << ", треугольников " << mesh.faces.size() << "\n";

    size_t slash = in.find_last_of("/\\");
    std::string base = in.substr(slash == std::string::npos ? 0 : slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);

    if (!exportObj(mesh, out, base)) { std::cerr << "Ошибка записи: " << out << "\n"; return 3; }
    std::cout << "Записан файл: " << out << "\n";

    visualize(mesh, base);
    return 0;
}
