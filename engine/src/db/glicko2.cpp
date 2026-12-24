// Copyright (C) 2026 Revengesuzuki
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional terms: see NOTICE
#include "db/glicko2.hpp"

#include <algorithm>
#include <cmath>

namespace rs::db {

namespace {
constexpr double SCALE = 173.7178;   // Glicko-2 works on (rating - 1500) / SCALE
constexpr double PI = 3.14159265358979323846;

double g_of(double phi) { return 1.0 / std::sqrt(1.0 + 3.0 * phi * phi / (PI * PI)); }
double e_of(double mu, double mu_j, double phi_j) { return 1.0 / (1.0 + std::exp(-g_of(phi_j) * (mu - mu_j))); }
} // namespace

Glicko glicko2_update(const Glicko& player, const std::vector<GlickoResult>& results, double tau, double rd_min, double rd_max) {
    const double mu = (player.rating - 1500.0) / SCALE;
    const double phi = player.rd / SCALE;
    const double sigma = player.vol;
    Glicko out = player;

    if (results.empty()) {   // only step 6 applies: the deviation grows with time
        out.rd = std::clamp(std::sqrt(phi * phi + sigma * sigma) * SCALE, rd_min, rd_max);
        return out;
    }

    // steps 3 and 4: estimated variance v and improvement delta
    double v_inv = 0.0, sum = 0.0;
    for (const auto& r : results) {
        const double mu_j = (r.rating - 1500.0) / SCALE, phi_j = r.rd / SCALE;
        const double g = g_of(phi_j), e = e_of(mu, mu_j, phi_j);
        v_inv += g * g * e * (1.0 - e);
        sum += g * (r.score - e);
    }
    const double v = 1.0 / v_inv;
    const double delta = v * sum;

    // step 5: the new volatility, found with the Illinois variant of regula falsi on f(x), where x = ln sigma^2
    const double a = std::log(sigma * sigma);
    auto f = [&](double x) {
        const double ex = std::exp(x), d = phi * phi + v + ex;
        return ex * (delta * delta - phi * phi - v - ex) / (2.0 * d * d) - (x - a) / (tau * tau);
    };
    double A = a, B;
    if (delta * delta > phi * phi + v) B = std::log(delta * delta - phi * phi - v);
    else {
        int k = 1;
        while (f(a - k * tau) < 0 && k < 1000) ++k;
        B = a - k * tau;
    }
    double fA = f(A), fB = f(B);
    for (int it = 0; it < 100 && std::abs(B - A) > 1e-6; ++it) {
        const double C = A + (A - B) * fA / (fB - fA), fC = f(C);
        if (fC * fB <= 0) { A = B; fA = fB; }
        else fA /= 2.0;
        B = C; fB = fC;
    }
    const double sigma2 = std::exp(A / 2.0);

    // steps 6 to 8: new deviation and rating
    const double phi_star = std::sqrt(phi * phi + sigma2 * sigma2);
    const double phi2 = 1.0 / std::sqrt(1.0 / (phi_star * phi_star) + 1.0 / v);
    const double mu2 = mu + phi2 * phi2 * sum;
    out.rating = mu2 * SCALE + 1500.0;
    out.rd = std::clamp(phi2 * SCALE, rd_min, rd_max);
    out.vol = sigma2;
    return out;
}

} // namespace rs::db
