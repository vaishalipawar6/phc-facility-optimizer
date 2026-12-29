// Quick C++ tool to check Chhattisgarh health facility spread from the AIKosh CSV
// and spit out a simple HTML/SVG map so I don't have to stare at terminal numbers.
// Note: road travel time here is an approx straight-line km proxy * 1.4 detour factor,
// not real Google Maps / ambulance routing.

#include <cmath>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

struct Facility {
    std::string name;
    std::string district;
    double lat = 0.0;
    double lon = 0.0;
    int beds = 0;
};

// Pulls one CSV field while respecting double quotes (Location_Coordinates has a comma inside)
static std::string next_csv_field(const std::string& line, size_t& pos) {
    std::string out;
    bool in_quotes = false;

    while (pos < line.size()) {
        char c = line[pos++];
        if (c == '"') {
            in_quotes = !in_quotes;
        } else if (c == ',' && !in_quotes) {
            break;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

static std::string trim_copy(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string to_lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return s;
}

// Very basic XML/HTML escaping so hospital names with '&' don't break the SVG
static std::string escape_html(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out.push_back(c);
    }
    return out;
}

static bool parse_coords(const std::string& raw, double& lat, double& lon) {
    std::string cleaned = trim_copy(raw);
    size_t comma = cleaned.find(',');
    if (comma == std::string::npos) return false;

    try {
        lat = std::stod(trim_copy(cleaned.substr(0, comma)));
        lon = std::stod(trim_copy(cleaned.substr(comma + 1)));
    } catch (...) {
        return false;
    }

    // Rough bounding box check for Chhattisgarh so stray typos don't ruin the map scale
    if (lat < 17.0 || lat > 25.0 || lon < 79.0 || lon > 85.0) return false;
    return true;
}

static double haversine_km(double lat1, double lon1, double lat2, double lon2) {
    const double R = 6371.0;
    const double deg2rad = 3.14159265358979323846 / 180.0;
    double dlat = (lat2 - lat1) * deg2rad;
    double dlon = (lon2 - lon1) * deg2rad;
    double a = std::sin(dlat / 2.0) * std::sin(dlat / 2.0) +
               std::cos(lat1 * deg2rad) * std::cos(lat2 * deg2rad) *
               std::sin(dlon / 2.0) * std::sin(dlon / 2.0);
    return 2.0 * R * std::asin(std::min(1.0, std::sqrt(a)));
}

// Reads the RHS file just to grab Chhattisgarh's latest specialists_shortfall if present
static std::string find_cg_shortfall(const std::string& rhs_path) {
    std::ifstream in(rhs_path);
    if (!in.is_open()) return "N/A";

    std::string line;
    std::getline(in, line); // skip header
    std::string latest = "N/A";

    while (std::getline(in, line)) {
        if (line.empty()) continue;
        size_t pos = 0;
        std::string year = next_csv_field(line, pos);
        std::string state = to_lower(trim_copy(next_csv_field(line, pos)));
        next_csv_field(line, pos); // iso
        next_csv_field(line, pos); // lgd
        next_csv_field(line, pos); // sub_series
        std::string metric = trim_copy(next_csv_field(line, pos));
        std::string val = trim_copy(next_csv_field(line, pos));

        if (state.find("chhattisgarh") != std::string::npos && metric == "specialists_shortfall") {
            latest = val + " (" + year + ")";
        }
    }
    return latest;
}

int main() {
    const std::string hosp_path = "data/hospital_directory.csv";
    const std::string rhs_path = "data/ds_mohfw_health_dynamics_rhs_facilities_manpower_2023_2025.csv";

    std::ifstream in(hosp_path);
    if (!in.is_open()) {
        std::cerr << "Could not open " << hosp_path << "\n";
        return 1;
    }

    std::string header;
    if (!std::getline(in, header)) return 1;

    // Map column names once instead of hardcoding magic numbers blindly
    std::vector<std::string> cols;
    {
        size_t pos = 0;
        while (pos < header.size()) cols.push_back(next_csv_field(header, pos));
    }

    int idx_coord = -1, idx_name = -1, idx_state = -1, idx_dist = -1, idx_beds = -1;
    for (int i = 0; i < (int)cols.size(); ++i) {
        std::string c = trim_copy(cols[i]);
        if (c == "Location_Coordinates") idx_coord = i;
        else if (c == "Hospital_Name") idx_name = i;
        else if (c == "State") idx_state = i;
        else if (c == "District") idx_dist = i;
        else if (c == "Total_Num_Beds") idx_beds = i;
    }

    if (idx_coord < 0 || idx_name < 0 || idx_state < 0 || idx_dist < 0) {
        std::cerr << "Missing expected columns in hospital_directory.csv\n";
        return 1;
    }

    std::vector<Facility> cg_points;
    int total_cg_rows = 0;
    std::string line;

    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::vector<std::string> row;
        size_t pos = 0;
        while (pos <= line.size()) {
            row.push_back(next_csv_field(line, pos));
            if (pos == 0) break;
            if (line.back() == '\r' && pos >= line.size()) break;
            if (pos >= line.size() && line[pos - 1] != ',') break;
        }
        if ((int)row.size() <= std::max({idx_coord, idx_name, idx_state, idx_dist})) continue;

        std::string state_l = to_lower(trim_copy(row[idx_state]));
        if (state_l.find("chhattisgarh") == std::string::npos) continue;
        total_cg_rows++;

        double lat = 0.0, lon = 0.0;
        if (!parse_coords(row[idx_coord], lat, lon)) continue;

        Facility f;
        f.name = trim_copy(row[idx_name]);
        f.district = trim_copy(row[idx_dist]);
        f.lat = lat;
        f.lon = lon;
        if (idx_beds >= 0 && idx_beds < (int)row.size()) {
            try {
                f.beds = (int)std::stod(trim_copy(row[idx_beds]));
            } catch (...) {
                f.beds = 0;
            }
        }
        cg_points.push_back(f);
    }

    if (cg_points.empty()) {
        std::cerr << "No valid Chhattisgarh coordinates found.\n";
        return 1;
    }

    // Current nearest-facility distance (km) for each geocoded point
    std::vector<double> base_dist(cg_points.size(), 1e9);
    for (size_t i = 0; i < cg_points.size(); ++i) {
        for (size_t j = 0; j < cg_points.size(); ++j) {
            if (i == j) continue;
            double d = haversine_km(cg_points[i].lat, cg_points[i].lon, cg_points[j].lat, cg_points[j].lon);
            if (d < base_dist[i]) base_dist[i] = d;
        }
    }

    // Pick the most isolated point as a candidate hub and check how much average gap drops
    size_t best_hub = 0;
    double best_avg = 1e9;
    for (size_t cand = 0; cand < cg_points.size(); ++cand) {
        double sum = 0.0;
        for (size_t i = 0; i < cg_points.size(); ++i) {
            double d = haversine_km(cg_points[i].lat, cg_points[i].lon, cg_points[cand].lat, cg_points[cand].lon);
            double improved = std::min(base_dist[i], d);
            sum += improved;
        }
        double avg = sum / cg_points.size();
        if (avg < best_avg) {
            best_avg = avg;
            best_hub = cand;
        }
    }

    double base_avg = 0.0;
    for (double d : base_dist) base_avg += d;
    base_avg /= cg_points.size();

    std::string shortfall = find_cg_shortfall(rhs_path);

    // Write a self-contained HTML + SVG report so it's easy to screenshot or host on GitHub Pages
    std::ofstream out("docs/preview.html");
    out << "<!doctype html><html><head><meta charset='utf-8'><title>CG Facility Spread</title>"
        << "<style>body{font-family:Arial,sans-serif;margin:24px;background:#f7f8fa;color:#1f2937}"
        << ".grid{display:flex;gap:16px;flex-wrap:wrap;margin-bottom:16px}"
        << ".card{background:#fff;border:1px solid #e5e7eb;border-radius:8px;padding:14px 18px;min-width:180px}"
        << ".label{font-size:12px;color:#6b7280}.val{font-size:22px;font-weight:700;margin-top:4px}"
        << "svg{background:#fff;border:1px solid #e5e7eb;border-radius:8px;width:100%;max-width:900px;height:auto}"
        << ".note{font-size:12px;color:#4b5563;margin-top:12px}</style></head><body>"
        << "<h2>Chhattisgarh Geocoded Facilities &amp; Hub Gap Check</h2>"
        << "<div class='grid'>"
        << "<div class='card'><div class='label'>CG Rows / Mapped</div><div class='val'>" << total_cg_rows << " / " << cg_points.size() << "</div></div>"
        << "<div class='card'><div class='label'>Avg Nearest Gap (Before)</div><div class='val'>" << std::round(base_avg * 10) / 10.0 << " km</div></div>"
        << "<div class='card'><div class='label'>With Candidate Hub</div><div class='val'>" << std::round(best_avg * 10) / 10.0 << " km</div></div>"
        << "<div class='card'><div class='label'>RHS Specialists Shortfall</div><div class='val'>" << escape_html(shortfall) << "</div></div>"
        << "</div>";

    double min_lat = 1e9, max_lat = -1e9, min_lon = 1e9, max_lon = -1e9;
    for (const auto& f : cg_points) {
        min_lat = std::min(min_lat, f.lat); max_lat = std::max(max_lat, f.lat);
        min_lon = std::min(min_lon, f.lon); max_lon = std::max(max_lon, f.lon);
    }

    out << "<svg viewBox='0 0 800 520'>\n";
    for (size_t i = 0; i < cg_points.size(); ++i) {
        double x = 40 + (cg_points[i].lon - min_lon) / std::max(1e-6, (max_lon - min_lon)) * 720;
        double y = 480 - (cg_points[i].lat - min_lat) / std::max(1e-6, (max_lat - min_lat)) * 440;
        std::string fill = (i == best_hub) ? "#d97706" : (base_dist[i] > 25.0 ? "#dc2626" : "#2563eb");
        double r = (i == best_hub) ? 8.0 : 4.0;
        out << "<circle cx='" << x << "' cy='" << y << "' r='" << r << "' fill='" << fill << "' opacity='0.85'>"
            << "<title>" << escape_html(cg_points[i].name + " (" + cg_points[i].district + ")") << "</title></circle>\n";
    }
    out << "</svg>";

    out << "<p class='note'>Candidate hub highlighted in amber: <b>"
        << escape_html(cg_points[best_hub].name) << "</b> (" << escape_html(cg_points[best_hub].district)
        << "). Red dots = &gt;25 km to nearest listed facility. Approx straight-line distance only; verify on ground.</p>"
        << "</body></html>\n";

    std::cout << "CG rows: " << total_cg_rows << ", mapped: " << cg_points.size()
              << ", avg gap: " << base_avg << " km -> " << best_avg << " km\n"
              << "Candidate hub: " << cg_points[best_hub].name << " (" << cg_points[best_hub].district << ")\n";
    return 0;
}
