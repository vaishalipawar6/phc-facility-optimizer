// Reads official Chhattisgarh facility coordinates + MoHFW RHS shortfall in C++,
// computes nearest-neighbor gaps, finds one candidate hub, and writes an
// interactive HTML map (Leaflet + OpenStreetMap) with legend & facility popups.

#include <algorithm>
#include <cmath>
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

static std::string next_csv_field(const std::string& line, size_t& pos) {
    std::string out;
    bool in_quotes = false;
    while (pos < line.size()) {
        char c = line[pos++];
        if (c == '"') in_quotes = !in_quotes;
        else if (c == ',' && !in_quotes) break;
        else out.push_back(c);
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

// Safe JSON/JS string escaping so quotes or backslashes in hospital names don't break JS
static std::string escape_js(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n' || c == '\r') out += " ";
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
    // Tighter Chhattisgarh bounding box to drop stray coordinate typos
    if (lat < 17.5 || lat > 24.5 || lon < 80.0 || lon > 84.5) return false;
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

static std::string find_cg_shortfall(const std::string& rhs_path) {
    std::ifstream in(rhs_path);
    if (!in.is_open()) return "N/A";
    std::string line;
    std::getline(in, line);
    std::string latest = "N/A";
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        size_t pos = 0;
        std::string year = next_csv_field(line, pos);
        std::string state = to_lower(trim_copy(next_csv_field(line, pos)));
        next_csv_field(line, pos);
        next_csv_field(line, pos);
        next_csv_field(line, pos);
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
        std::cerr << "Missing expected columns.\n";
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
        if (to_lower(trim_copy(row[idx_state])).find("chhattisgarh") == std::string::npos) continue;
        total_cg_rows++;

        double lat = 0.0, lon = 0.0;
        if (!parse_coords(row[idx_coord], lat, lon)) continue;

        Facility f;
        f.name = trim_copy(row[idx_name]);
        f.district = trim_copy(row[idx_dist]);
        f.lat = lat;
        f.lon = lon;
        if (idx_beds >= 0 && idx_beds < (int)row.size()) {
            try { f.beds = (int)std::stod(trim_copy(row[idx_beds])); } catch (...) { f.beds = 0; }
        }
        cg_points.push_back(f);
    }

    std::vector<double> base_dist(cg_points.size(), 1e9);
    for (size_t i = 0; i < cg_points.size(); ++i) {
        for (size_t j = 0; j < cg_points.size(); ++j) {
            if (i == j) continue;
            double d = haversine_km(cg_points[i].lat, cg_points[i].lon, cg_points[j].lat, cg_points[j].lon);
            if (d < base_dist[i]) base_dist[i] = d;
        }
    }

    size_t best_hub = 0;
    double best_avg = 1e9;
    for (size_t cand = 0; cand < cg_points.size(); ++cand) {
        double sum = 0.0;
        for (size_t i = 0; i < cg_points.size(); ++i) {
            double d = haversine_km(cg_points[i].lat, cg_points[i].lon, cg_points[cand].lat, cg_points[cand].lon);
            sum += std::min(base_dist[i], d);
        }
        double avg = sum / cg_points.size();
        if (avg < best_avg) { best_avg = avg; best_hub = cand; }
    }

    double base_avg = 0.0;
    for (double d : base_dist) base_avg += d;
    base_avg /= cg_points.size();

    std::string shortfall = find_cg_shortfall(rhs_path);

    std::ofstream out("docs/preview.html");
    out << "<!doctype html><html><head><meta charset='utf-8'>"
        << "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        << "<title>Chhattisgarh Health Facility Map</title>"
        << "<link rel='stylesheet' href='https://unpkg.com/leaflet@1.9.4/dist/leaflet.css'/>"
        << "<style>"
        << "body{font-family:Arial,sans-serif;margin:20px;background:#f7f8fa;color:#1f2937}"
        << "h2{margin:0 0 14px 0}"
        << ".grid{display:flex;gap:14px;flex-wrap:wrap;margin-bottom:14px}"
        << ".card{background:#fff;border:1px solid #e5e7eb;border-radius:8px;padding:12px 16px;min-width:170px}"
        << ".label{font-size:12px;color:#6b7280}.val{font-size:21px;font-weight:700;margin-top:4px}"
        << "#map{height:560px;width:100%;max-width:1050px;border:1px solid #e5e7eb;border-radius:8px}"
        << ".legend{background:#fff;padding:10px 12px;border-radius:6px;border:1px solid #d1d5db;font-size:12px;line-height:1.8}"
        << ".dot{display:inline-block;width:11px;height:11px;border-radius:50%;margin-right:6px;vertical-align:middle}"
        << ".note{font-size:12px;color:#4b5563;margin-top:10px;max-width:1050px}"
        << "</style></head><body>"
        << "<h2>Chhattisgarh Geocoded Facilities &amp; Hub Gap Check</h2>"
        << "<div class='grid'>"
        << "<div class='card'><div class='label'>CG Rows / Mapped</div><div class='val'>" << total_cg_rows << " / " << cg_points.size() << "</div></div>"
        << "<div class='card'><div class='label'>Avg Nearest Gap (Before)</div><div class='val'>" << std::round(base_avg * 10) / 10.0 << " km</div></div>"
        << "<div class='card'><div class='label'>With Candidate Hub</div><div class='val'>" << std::round(best_avg * 10) / 10.0 << " km</div></div>"
        << "<div class='card'><div class='label'>RHS Specialists Shortfall</div><div class='val'>" << escape_js(shortfall) << "</div></div>"
        << "</div>"
        << "<div id='map'></div>"
        << "<p class='note'><b>How to read:</b> Click any dot to see its exact name, district, beds, and distance to the nearest listed facility. "
        << "Hover for a quick label. Candidate hub: <b>" << escape_js(cg_points[best_hub].name)
        << " (" << escape_js(cg_points[best_hub].district) << ")</b>. Distances are straight-line estimates from AIKosh directory coordinates.</p>"
        << "<script src='https://unpkg.com/leaflet@1.9.4/dist/leaflet.js'></script>"
        << "<script>"
        << "const map = L.map('map').setView([21.27, 81.86], 7);"
        << "L.tileLayer('https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png',{maxZoom:18,attribution:'&copy; OpenStreetMap contributors'}).addTo(map);"
        << "const points = [\n";

    for (size_t i = 0; i < cg_points.size(); ++i) {
        double gap = std::round(base_dist[i] * 10) / 10.0;
        out << "  {lat:" << cg_points[i].lat << ",lon:" << cg_points[i].lon
            << ",name:\"" << escape_js(cg_points[i].name)
            << "\",dist:\"" << escape_js(cg_points[i].district)
            << "\",beds:" << cg_points[i].beds
            << ",gap:" << gap
            << ",hub:" << (i == best_hub ? "true" : "false") << "},\n";
    }

    out << "];\n"
        << "points.forEach(p => {\n"
        << "  const color = p.hub ? '#d97706' : (p.gap > 25 ? '#dc2626' : '#2563eb');\n"
        << "  const radius = p.hub ? 9 : 5;\n"
        << "  const m = L.circleMarker([p.lat, p.lon], {radius:radius, color:'#fff', weight:1, fillColor:color, fillOpacity:0.9}).addTo(map);\n"
        << "  const popup = `<b>${p.name}</b><br/>District: ${p.dist}<br/>Beds listed: ${p.beds}<br/>Nearest facility: ${p.gap} km${p.hub ? '<br/><b>&#9733; Recommended Candidate Hub</b>' : ''}`;\n"
        << "  m.bindPopup(popup);\n"
        << "  m.bindTooltip(p.name + ' (' + p.dist + ')', {direction:'top'});\n"
        << "  if (p.hub) { m.openPopup(); }\n"
        << "});\n"
        << "const legend = L.control({position:'bottomright'});\n"
        << "legend.onAdd = function() {\n"
        << "  const div = L.DomUtil.create('div', 'legend');\n"
        << "  div.innerHTML = '<b>Legend</b><br/>'"
        << "    + '<span class=\"dot\" style=\"background:#2563eb\"></span>&le; 25 km to nearest facility<br/>'"
        << "    + '<span class=\"dot\" style=\"background:#dc2626\"></span>&gt; 25 km (underserved gap)<br/>'"
        << "    + '<span class=\"dot\" style=\"background:#d97706\"></span>Candidate Hub (biggest gap drop)';\n"
        << "  return div;\n"
        << "};\n"
        << "legend.addTo(map);\n"
        << "</script></body></html>\n";

    std::cout << "Updated docs/preview.html with Leaflet map, legend, and popups.\n";
    return 0;
}