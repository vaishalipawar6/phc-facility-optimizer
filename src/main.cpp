// Reads official Chhattisgarh facility coordinates + MoHFW RHS shortfall in C++,
// tracks data-quality dropouts, computes nearest-neighbor gaps, filters candidate
// hubs to public-sounding names, draws before/after catchment lines, and writes
// an edge-to-edge Leaflet + OSM report with zoom-gated labels and filters.

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

struct Facility {
    std::string name;
    std::string district;
    double lat = 0.0;
    double lon = 0.0;
    int beds = 0;
    bool is_public = false;
};

struct DistrictStats {
    int mapped = 0;
    int public_matches = 0;
    int over_threshold_base = 0;
    double sum_gap = 0.0;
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

// Simple name check because Hospital_Category is mostly '0' in the Chhattisgarh slice
static bool looks_like_public(const std::string& name) {
    std::string s = to_lower(name);
    const char* keys[] = {
        "chc", "phc", "sub centre", "subcentre", "district hospital",
        "dist hospital", "medical college", "govt", "government",
        "civil hospital", "primary health", "community health"
    };
    for (const char* k : keys) {
        if (s.find(k) != std::string::npos) return true;
    }
    return false;
}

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

// Returns: 0 = valid, 1 = missing/unparseable, 2 = outside CG bounding box
static int parse_coords(const std::string& raw, double& lat, double& lon) {
    std::string cleaned = trim_copy(raw);
    if (cleaned.empty() || cleaned == "0" || to_lower(cleaned) == "na") return 1;
    size_t comma = cleaned.find(',');
    if (comma == std::string::npos) return 1;
    try {
        lat = std::stod(trim_copy(cleaned.substr(0, comma)));
        lon = std::stod(trim_copy(cleaned.substr(comma + 1)));
    } catch (...) {
        return 1;
    }
    if (lat < 17.5 || lat > 24.5 || lon < 80.0 || lon > 84.5) return 2;
    return 0;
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
    int missing_coord_rows = 0;
    int out_of_bounds_rows = 0;
    int zero_bed_mapped_rows = 0;
    int public_count = 0;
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
        int status = parse_coords(row[idx_coord], lat, lon);
        if (status == 1) { missing_coord_rows++; continue; }
        if (status == 2) { out_of_bounds_rows++; continue; }

        Facility f;
        f.name = trim_copy(row[idx_name]);
        f.district = trim_copy(row[idx_dist]);
        if (f.district.empty()) f.district = "Unspecified";
        f.lat = lat;
        f.lon = lon;
        f.is_public = looks_like_public(f.name);
        if (f.is_public) public_count++;
        if (idx_beds >= 0 && idx_beds < (int)row.size()) {
            try { f.beds = (int)std::stod(trim_copy(row[idx_beds])); } catch (...) { f.beds = 0; }
        }
        if (f.beds <= 0) zero_bed_mapped_rows++;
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
    bool found_public_hub = false;

    for (size_t cand = 0; cand < cg_points.size(); ++cand) {
        if (!cg_points[cand].is_public) continue;
        found_public_hub = true;
        double sum = 0.0;
        for (size_t i = 0; i < cg_points.size(); ++i) {
            double d = haversine_km(cg_points[i].lat, cg_points[i].lon, cg_points[cand].lat, cg_points[cand].lon);
            sum += std::min(base_dist[i], d);
        }
        double avg = sum / cg_points.size();
        if (avg < best_avg) { best_avg = avg; best_hub = cand; }
    }

    if (!found_public_hub) {
        for (size_t cand = 0; cand < cg_points.size(); ++cand) {
            double sum = 0.0;
            for (size_t i = 0; i < cg_points.size(); ++i) {
                double d = haversine_km(cg_points[i].lat, cg_points[i].lon, cg_points[cand].lat, cg_points[cand].lon);
                sum += std::min(base_dist[i], d);
            }
            double avg = sum / cg_points.size();
            if (avg < best_avg) { best_avg = avg; best_hub = cand; }
        }
    }

    std::vector<double> after_dist(cg_points.size(), 0.0);
    int improved_count = 0;
    double base_avg = 0.0;
    std::map<std::string, DistrictStats> dist_map;

    for (size_t i = 0; i < cg_points.size(); ++i) {
        double d_hub = haversine_km(cg_points[i].lat, cg_points[i].lon, cg_points[best_hub].lat, cg_points[best_hub].lon);
        after_dist[i] = std::min(base_dist[i], d_hub);
        if (i != best_hub && d_hub < base_dist[i]) improved_count++;

        base_avg += base_dist[i];
        DistrictStats& ds = dist_map[cg_points[i].district];
        ds.mapped++;
        if (cg_points[i].is_public) ds.public_matches++;
        if (base_dist[i] > 25.0) ds.over_threshold_base++;
        ds.sum_gap += base_dist[i];
    }
    base_avg /= std::max<size_t>(1, cg_points.size());

    std::string shortfall = find_cg_shortfall(rhs_path);

    std::ofstream out("docs/preview.html");
    out << "<!doctype html><html><head><meta charset='utf-8'>"
        << "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        << "<title>Chhattisgarh Health Facility Map</title>"
        << "<link rel='stylesheet' href='https://unpkg.com/leaflet@1.9.4/dist/leaflet.css'/>"
        << "<style>"
        << "body{font-family:Arial,sans-serif;margin:16px;background:#f7f8fa;color:#1f2937}"
        << "h2{margin:0 0 14px 0}"
        << ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(200px,1fr));gap:14px;margin-bottom:14px;width:100%}"
        << ".card{background:#fff;border:1px solid #e5e7eb;border-radius:8px;padding:12px 16px;box-sizing:border-box}"
        << ".label{font-size:12px;color:#6b7280}.val{font-size:21px;font-weight:700;margin-top:4px}"
        << ".audit{background:#fff;border:1px solid #e5e7eb;border-radius:8px;padding:12px 16px;margin-bottom:14px;width:100%;box-sizing:border-box;font-size:13px;line-height:1.55}"
        << ".controls{display:flex;gap:10px;flex-wrap:wrap;align-items:center;margin-bottom:12px;width:100%;box-sizing:border-box}"
        << ".controls select,.controls input,.controls button{padding:7px 10px;border:1px solid #d1d5db;border-radius:6px;background:#fff;font-size:13px}"
        << ".controls button{cursor:pointer}"
        << ".controls label{font-size:13px;display:inline-flex;align-items:center;gap:6px;cursor:pointer}"
        << "#map{height:560px;width:100%;box-sizing:border-box;border:1px solid #e5e7eb;border-radius:8px}"
        << ".legend{background:#fff;padding:10px 12px;border-radius:6px;border:1px solid #d1d5db;font-size:12px;line-height:1.8}"
        << ".dot{display:inline-block;width:11px;height:11px;border-radius:50%;margin-right:6px;vertical-align:middle}"
        << ".fac-label{background:transparent;border:none}"
        << ".fac-label span{background:rgba(255,255,255,0.92);border:1px solid #cbd5e1;border-radius:4px;padding:1px 5px;font-size:11px;color:#111827;white-space:nowrap;box-shadow:0 1px 2px rgba(0,0,0,0.08)}"
        << ".table-wrap{margin-top:16px;width:100%;box-sizing:border-box;background:#fff;border:1px solid #e5e7eb;border-radius:8px;overflow:auto}"
        << "table{width:100%;border-collapse:collapse;font-size:13px}"
        << "th,td{padding:9px 12px;border-bottom:1px solid #e5e7eb;text-align:left}"
        << "th{background:#f3f4f6;font-weight:600;color:#111827}"
        << ".note{font-size:12px;color:#4b5563;margin-top:10px;width:100%;box-sizing:border-box}"
        << "</style></head><body>"
        << "<h2>Chhattisgarh Geocoded Facilities &amp; Hub Gap Check</h2>"
        << "<div class='grid'>"
        << "<div class='card'><div class='label'>Mapped (Public Match)</div><div class='val'>" << cg_points.size() << " (" << public_count << ")</div></div>"
        << "<div class='card'><div class='label'>Avg Nearest Gap (Before)</div><div class='val'>" << std::round(base_avg * 10) / 10.0 << " km</div></div>"
        << "<div class='card'><div class='label'>With Public Hub</div><div class='val'>" << std::round(best_avg * 10) / 10.0 << " km</div></div>"
        << "<div class='card'><div class='label'>RHS Specialists Shortfall</div><div class='val'>" << escape_js(shortfall) << "</div></div>"
        << "</div>"
        << "<div class='audit'><b>Data-Quality Audit (AIKosh Chhattisgarh slice):</b> "
        << total_cg_rows << " state rows total &rarr; <b>" << cg_points.size() << " mapped</b>, "
        << missing_coord_rows << " dropped (missing/unparseable coords), "
        << out_of_bounds_rows << " dropped (outside 17.5&ndash;24.5&deg;N, 80.0&ndash;84.5&deg;E box). "
        << "Bed counts are 0/blank on " << zero_bed_mapped_rows << " of " << cg_points.size() << " mapped rows, so capacity is not weighted.</div>"
        << "<div class='controls'>"
        << "<select id='districtFilter'><option value='ALL'>All districts</option></select>"
        << "<select id='thresholdFilter'>"
        << "<option value='15'>Flag gap &gt; 15 km</option>"
        << "<option value='25' selected>Flag gap &gt; 25 km</option>"
        << "<option value='40'>Flag gap &gt; 40 km</option>"
        << "</select>"
        << "<input id='searchInput' type='text' placeholder='Search facility name...'/>"
        << "<label><input id='linesToggle' type='checkbox' checked/> Catchment lines (" << improved_count << " improved)</label>"
        << "<button id='resetViewBtn' type='button'>Reset view</button>"
        << "<span id='zoomReadout' style='font-size:12px;color:#4b5563'>Zoom: 7</span>"
        << "</div>"
        << "<div id='map'></div>"
        << "<div class='table-wrap'><table><thead><tr>"
        << "<th>District</th><th>Mapped</th><th>Public Match</th><th>Avg Nearest Gap</th><th>&gt;25 km (Base)</th>"
        << "</tr></thead><tbody id='districtRows'></tbody></table></div>"
        << "<p class='note'><b>How to read:</b> Dashed amber lines connect the selected public hub (<b>"
        << escape_js(cg_points[best_hub].name) << ", " << escape_js(cg_points[best_hub].district)
        << "</b>) to facilities whose straight-line nearest gap drops. Hub label shows at zoom 7+; facility names appear at zoom 9+. Caveat: Haversine distance is a proxy, not road or monsoon routing.</p>"
        << "<script src='https://unpkg.com/leaflet@1.9.4/dist/leaflet.js'></script>"
        << "<script>"
        << "const cgCenter = [21.27, 81.86];"
        << "const cgZoom = 7;"
        << "const cgBounds = [[17.5, 80.0], [24.5, 84.5]];"
        << "const map = L.map('map',{maxBounds:cgBounds,maxBoundsViscosity:0.7,minZoom:6}).setView(cgCenter,cgZoom);"
        << "L.tileLayer('https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png',{maxZoom:18,attribution:'&copy; OpenStreetMap contributors'}).addTo(map);"
        << "const hub = {lat:" << cg_points[best_hub].lat << ",lon:" << cg_points[best_hub].lon
        << ",name:\"" << escape_js(cg_points[best_hub].name) << "\"};\n"
        << "const points = [\n";

    for (size_t i = 0; i < cg_points.size(); ++i) {
        double gap_base = std::round(base_dist[i] * 10) / 10.0;
        double gap_after = std::round(after_dist[i] * 10) / 10.0;
        bool improved = (i != best_hub && after_dist[i] < base_dist[i] - 1e-6);
        out << "  {lat:" << cg_points[i].lat << ",lon:" << cg_points[i].lon
            << ",name:\"" << escape_js(cg_points[i].name)
            << "\",dist:\"" << escape_js(cg_points[i].district)
            << "\",beds:" << cg_points[i].beds
            << ",gap:" << gap_base
            << ",after:" << gap_after
            << ",improved:" << (improved ? "true" : "false")
            << ",pub:" << (cg_points[i].is_public ? "true" : "false")
            << ",hub:" << (i == best_hub ? "true" : "false") << "},\n";
    }

    out << "];\n"
        << "const districts = [\n";
    for (const auto& kv : dist_map) {
        double avg_d = std::round((kv.second.sum_gap / std::max(1, kv.second.mapped)) * 10) / 10.0;
        out << "  {name:\"" << escape_js(kv.first)
            << "\",mapped:" << kv.second.mapped
            << ",pub:" << kv.second.public_matches
            << ",avg:" << avg_d
            << ",over25:" << kv.second.over_threshold_base << "},\n";
    }

    out << "];\n"
        << "const distSelect = document.getElementById('districtFilter');\n"
        << "districts.forEach(d => { const o = document.createElement('option'); o.value = d.name; o.textContent = d.name + ' (' + d.mapped + ')'; distSelect.appendChild(o); });\n"
        << "const tbody = document.getElementById('districtRows');\n"
        << "function renderTable() {\n"
        << "  const sel = distSelect.value;\n"
        << "  const rows = districts.filter(d => sel === 'ALL' || d.name === sel);\n"
        << "  tbody.innerHTML = rows.map(d => '<tr><td>' + d.name + '</td><td>' + d.mapped + '</td><td>' + d.pub + '</td><td>' + d.avg + ' km</td><td>' + d.over25 + '</td></tr>').join('');\n"
        << "}\n"
        << "const layer = L.layerGroup().addTo(map);\n"
        << "const lineLayer = L.layerGroup().addTo(map);\n"
        << "const labelLayer = L.layerGroup().addTo(map);\n"
        << "let publicOnly = false;\n"
        << "function escapeHtml(s) {\n"
        << "  return String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/\"/g,'&quot;');\n"
        << "}\n"
        << "function renderPoints() {\n"
        << "  layer.clearLayers();\n"
        << "  lineLayer.clearLayers();\n"
        << "  labelLayer.clearLayers();\n"
        << "  const selDist = distSelect.value;\n"
        << "  const thresh = parseFloat(document.getElementById('thresholdFilter').value);\n"
        << "  const q = document.getElementById('searchInput').value.trim().toLowerCase();\n"
        << "  const showLines = document.getElementById('linesToggle').checked;\n"
        << "  points.forEach(p => {\n"
        << "    if (publicOnly && !p.pub && !p.hub) return;\n"
        << "    if (selDist !== 'ALL' && p.dist !== selDist && !p.hub) return;\n"
        << "    if (q && !p.name.toLowerCase().includes(q) && !p.hub) return;\n"
        << "    const color = p.hub ? '#d97706' : (p.gap > thresh ? '#dc2626' : '#2563eb');\n"
        << "    const radius = p.hub ? 9 : 5;\n"
        << "    const m = L.circleMarker([p.lat, p.lon], {radius:radius, color:'#fff', weight:1, fillColor:color, fillOpacity:0.9});\n"
        << "    const kind = p.pub ? 'Public/Govt (name match)' : 'Unclassified/Other';\n"
        << "    const gapLine = p.improved ? `Nearest: ${p.gap} km &rarr; ${p.after} km` : `Nearest facility: ${p.gap} km`;\n"
        << "    const popup = `<b>${escapeHtml(p.name)}</b><br/>Type: ${kind}<br/>District: ${escapeHtml(p.dist)}<br/>Beds listed: ${p.beds}<br/>${gapLine}${p.hub ? '<br/><b>&#9733; Selected Public Hub</b>' : ''}`;\n"
        << "    m.bindPopup(popup);\n"
        << "    m.bindTooltip(p.name + ' (' + p.dist + ')', {direction:'top'});\n"
        << "    if (p.hub) { m.openPopup(); }\n"
        << "    m.addTo(layer);\n"
        << "    const lbl = L.marker([p.lat, p.lon], {\n"
        << "      interactive: false,\n"
        << "      icon: L.divIcon({\n"
        << "        className: 'fac-label',\n"
        << "        html: '<span>' + escapeHtml(p.name) + '</span>',\n"
        << "        iconSize: null,\n"
        << "        iconAnchor: [-6, 10]\n"
        << "      })\n"
        << "    });\n"
        << "    lbl._minZoom = p.hub ? 7 : 9;\n"
        << "    labelLayer.addLayer(lbl);\n"
        << "    if (showLines && p.improved) {\n"
        << "      L.polyline([[hub.lat, hub.lon], [p.lat, p.lon]], {color:'#d97706', weight:1.5, opacity:0.65, dashArray:'4,5'}).addTo(lineLayer);\n"
        << "    }\n"
        << "  });\n"
        << "  renderTable();\n"
        << "  syncZoomLabels();\n"
        << "}\n"
        << "function syncZoomLabels() {\n"
        << "  const z = map.getZoom();\n"
        << "  const zEl = document.getElementById('zoomReadout');\n"
        << "  if (zEl) zEl.textContent = 'Zoom: ' + z;\n"
        << "  labelLayer.eachLayer(lbl => {\n"
        << "    const el = lbl.getElement();\n"
        << "    if (!el) return;\n"
        << "    el.style.display = (z >= (lbl._minZoom || 9)) ? '' : 'none';\n"
        << "  });\n"
        << "}\n"
        << "renderPoints();\n"
        << "map.on('zoomend', syncZoomLabels);\n"
        << "map.whenReady(syncZoomLabels);\n"
        << "const legend = L.control({position:'bottomright'});\n"
        << "legend.onAdd = function() {\n"
        << "  const div = L.DomUtil.create('div', 'legend');\n"
        << "  div.innerHTML = '<b>Legend</b><br/>'"
        << "    + '<span class=\"dot\" style=\"background:#2563eb\"></span>Within gap threshold<br/>'"
        << "    + '<span class=\"dot\" style=\"background:#dc2626\"></span>Above gap threshold<br/>'"
        << "    + '<span class=\"dot\" style=\"background:#d97706\"></span>Candidate Public Hub<br/>'"
        << "    + '<label style=\"display:block;margin-top:6px;cursor:pointer\"><input id=\"pubToggle\" type=\"checkbox\"/> Public/Govt only</label>';\n"
        << "  L.DomEvent.disableClickPropagation(div);\n"
        << "  return div;\n"
        << "};\n"
        << "legend.addTo(map);\n"
        << "document.getElementById('pubToggle').addEventListener('change', (e) => { publicOnly = e.target.checked; renderPoints(); });\n"
        << "distSelect.addEventListener('change', renderPoints);\n"
        << "document.getElementById('thresholdFilter').addEventListener('change', renderPoints);\n"
        << "document.getElementById('searchInput').addEventListener('input', renderPoints);\n"
        << "document.getElementById('linesToggle').addEventListener('change', renderPoints);\n"
        << "document.getElementById('resetViewBtn').addEventListener('click', () => { map.setView(cgCenter, cgZoom); });\n"
        << "</script></body></html>\n";

    std::cout << "Improved facilities with hub: " << improved_count << "\n";
    return 0;
}