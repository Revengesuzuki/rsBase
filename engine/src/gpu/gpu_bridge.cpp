// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "../gpu/gpu_bridge.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>

#include "../eval/nnue.hpp"

namespace rs::GPU {

bool write_pack(const std::string& path, std::vector<Data::PackedSample>& data, uint32_t seed) {
    std::mt19937_64 rng(seed);
    std::shuffle(data.begin(), data.end(), rng);
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    const uint64_t n = data.size();
    out.write("RSPK", 4);
    out.write(reinterpret_cast<const char*>(&PACK_VERSION), sizeof(PACK_VERSION));
    out.write(reinterpret_cast<const char*>(&n), sizeof(n));
    out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(n * sizeof(Data::PackedSample)));
    return bool(out);
}

uint64_t pack_count(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    char magic[4] = {};
    uint32_t ver = 0;
    uint64_t n = 0;
    if (!in.read(magic, 4) || std::memcmp(magic, "RSPK", 4) != 0) return 0;
    if (!in.read(reinterpret_cast<char*>(&ver), 4) || ver != PACK_VERSION) return 0;
    if (!in.read(reinterpret_cast<char*>(&n), 8)) return 0;
    return n;
}

namespace {

bool read_pack_head(const std::string& path, size_t n, std::vector<Data::PackedSample>& out) {
    const uint64_t total = pack_count(path);
    if (total == 0) return false;
    n = size_t(std::min<uint64_t>(n, total));
    std::ifstream in(path, std::ios::binary);
    in.seekg(16);
    out.resize(n);
    in.read(reinterpret_cast<char*>(out.data()), std::streamsize(n * sizeof(Data::PackedSample)));
    return bool(in);
}

} // namespace

bool command(const std::string& args) {
    std::istringstream is(args);
    std::string sub;
    is >> sub;
    if (sub == "export") {
        std::string in_path, out_path, opt;
        is >> in_path >> out_path >> opt;
        auto net = std::make_unique<NNUE::Network>();
        if (!net->load(in_path)) { std::cout << "info string gpu export: cannot read " << in_path << std::endl; return true; }
        Data::NNUETrainer tr;
        tr.load_from_network(*net, false);
        if (opt == "buckets") tr.enable_buckets();
        const bool ok = tr.save_float(out_path);
        std::cout << "info string gpu export: " << (ok ? "wrote " : "FAILED ") << out_path << " (ft " << tr.ft_dim()
                  << (tr.has_threats() ? ", threats" : "") << ", " << tr.heads() << " head(s))" << std::endl;
        return true;
    }
    if (sub == "import") {
        std::string in_path, out_path;
        is >> in_path >> out_path;
        Data::NNUETrainer tr;
        if (!tr.load_float(in_path)) { std::cout << "info string gpu import: cannot read " << in_path << std::endl; return true; }
        auto net = std::make_unique<NNUE::Network>();
        tr.export_to_network(*net);
        const bool ok = net->save(out_path);
        std::cout << "info string gpu import: " << (ok ? "wrote " : "FAILED ") << out_path << std::endl;
        return true;
    }
    if (sub == "reference") {
        std::string rsf, pack, out_path;
        size_t n = 0;
        is >> rsf >> pack >> n >> out_path;
        Data::NNUETrainer tr;
        std::vector<Data::PackedSample> data;
        if (!tr.load_float(rsf) || !read_pack_head(pack, n, data)) {
            std::cout << "info string gpu reference: cannot read " << rsf << " / " << pack << std::endl;
            return true;
        }
        std::vector<float> cp(data.size());
        for (size_t i = 0; i < data.size(); ++i) cp[i] = tr.forward_packed(data[i]);
        std::ofstream out(out_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(cp.data()), std::streamsize(cp.size() * sizeof(float)));
        std::cout << "info string gpu reference: wrote " << cp.size() << " evaluations to " << out_path << std::endl;
        return true;
    }
    if (sub == "info") {
        std::string pack;
        is >> pack;
        std::cout << "info string gpu info: " << pack << " holds " << pack_count(pack) << " positions" << std::endl;
        return true;
    }
    return false;
}

} // namespace rs::GPU
