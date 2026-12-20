#include "verify.hpp"

void testCache(const Format &f) {
    Lists sets(f.regions * f.passes);
    sets.at(0) = {0, 1, 2, 3, 5, 6, 9, 10, 11, 1100, 150001, f.faces - 1};
    sets.back() = {f.faces - 1};
    Bytes file = pack(f, sets);
    Packed data(f, file);
    for (size_t i = 0; i < sets.size(); i++)
        require(sets[i] == data.get(i));
    auto rejects = [](const Format &header, const Bytes &input) {
        try {
            Packed checked(header, input);
        } catch (const runtime_error &) {
            return;
        }
        throw runtime_error("Accepted bad visibility data");
    };
    Format stale = f;
    stale.indices ^= 1;
    rejects(stale, file);
    stale = f;
    stale.vertices ^= 1;
    rejects(stale, file);
    stale = f;
    stale.segments[63][0] ^= 1;
    rejects(stale, file);
    file.back() ^= 1;
    rejects(f, file);
    file.resize(file.size() / 2);
    rejects(f, file);
    puts("Checked empty, sparse and consecutive IDs, changed meshes, wrong route and "
         "damaged files");
}
void testRoute(Course *road, const vector<Region> &layout) {
    auto a = road->net->cave, b = road->net->rim;
    for (int i = 0; i < 64; i++) {
        auto s = layout.at(i);
        require(lookup(road, layout, s.lower, s.first) == i);
        require(lookup(road, layout, s.lower, (s.first + s.last) / 2) == i);
        require(lookup(road, layout, s.lower, nextafterf(s.last, s.first)) == i);
    }
    require(lookup(road, layout, false, b->length) == 0);
    require(lookup(road, layout, true, a->length) == 0);
    require(lookup(road, layout, false, -1) == 63);
    if (a != b) {
        require(lookup(road, layout, false, b->fork) !=
                lookup(road, layout, true, a->fork));
        require(lookup(road, layout, false, b->join) ==
                lookup(road, layout, true, a->join));
    }
    puts("Checked each region along track Y in metres, both routes and lap wrap");
}

int main(int argc, char **argv) try {
    if (argc == 3 && string(argv[1]) == "--geometry") {
        if (string(argv[2]) == "Canyon")
            setenv("EUROPA_CANYON", "1", 1);
        else
            unsetenv("EUROPA_CANYON");
        init(argc, argv);
        Track track(argv[2], true);
        return 0;
    }
    if (argc < 3 || argc > 7 || getenv("EUROPA_CANYON"))
        throw runtime_error(
            "Use visibility --geometry TRACK or "
            "visibility TRACK OUTPUT [width] [steps] [lanes] [check|reload]");
    string path = argv[2];
    int w = argc > 3 ? atoi(argv[3]) : 256;
    int steps = argc > 4 ? atoi(argv[4]) : 3;
    int lanes = argc > 5 ? atoi(argv[5]) : 1;
    string mode = argc > 6 ? argv[6] : "";
    if (w < 32 || w > 3072 || w % 16 || steps < 2 || steps > 128 || lanes < 1 ||
        lanes > 7)
        throw runtime_error("Invalid image width, sample count or lane count");
    if (mode != "" && mode != "check" && mode != "reload")
        throw runtime_error("Expected check or reload");
    init(argc, argv);
    Track track(argv[1]);
    Screen screen;
    auto begin = Clock::now();
    Scene scene(track);
    Format fmt(scene, track, w, steps, lanes);
    auto views = sweep(track.road, scene.layout, steps, lanes, false);
    Renderer gpu(scene);
    auto start = Clock::now();
    Lists sets;
    if (mode != "reload") {
        sets = gpu.bake(views, w);
        auto bake = elapsed(start);
        start = Clock::now();
        auto bytes = pack(fmt, sets);
        save(path, bytes);
        printf("%zu views. Bake %.2f ms, save %.2f ms, with setup %.2f ms, %zu bytes\n",
               views.size() * scene.passes, bake, elapsed(start), elapsed(begin),
               bytes.size());
    }
    start = Clock::now();
    Packed data(fmt, readFile(path));
    printf("Read and check %.2f ms, %zu bytes before expanding region lists\n",
           elapsed(start), data.raw.size());
    if (!sets.empty()) {
        for (size_t i = 0; i < sets.size(); i++)
            require(sets[i] == data.get(i));
        sets.clear();
    }
    for (int p = 0; p < scene.passes; p++) {
        long n = 0;
        for (int i = 0; i < 64; i++)
            n += data.count(i * scene.passes + p);
        printf("%s, %.2f triangles per region, %.2f indices\n",
               p ? "Reflection" : "Main", n / 64., 3. * n / 64.);
    }
    if (mode != "") {
        testCache(fmt);
        testRoute(track.road, scene.layout);
        Verify verify(gpu);
        if (mode == "check") {
            printf("Replaying bake views\n");
            verify.test(views, data, w, true);
            printf("Checking independent views\n");
            verify.test(sweep(track.road, scene.layout, 6, 1, true), data, 3072);
        } else if (mode == "reload") {
            printf("Checking reverse, sideways and elevated cameras\n");
            verify.test(unusual(track.road, scene.layout), data, 3072);
        }
    }
    return 0;
} catch (const exception &e) {
    fprintf(stderr, "%s\n", e.what());
    return 1;
}
