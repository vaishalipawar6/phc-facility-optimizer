# Official Data Sources

## 1. National Hospital Directory with Geo Code
- **File:** `hospital_directory.csv`
- **Portal:** AIKosh (IndiaAI) — NIHFW (GODL license)
- **Rows:** 30,273 facilities across India (48 columns)
- **Key fields used:** `Hospital_Name`, `State`, `District`, `Location_Coordinates`, `Hospital_Category`, `Hospital_Care_Type`, `Total_Num_Beds`
- **Caveats:** Some rows contain placeholder `0` values or missing/duplicate coordinates; rows without valid lat/lon pairs are dropped before routing.

## 2. MoHFW Health Dynamics / Rural Health Statistics (2023–2025)
- **File:** `ds_mohfw_health_dynamics_rhs_facilities_manpower_2023_2025.csv`
- **Portal:** IndiaSets / MoHFW RHS (GODL-India)
- **Rows:** 911 rows (`as_of_release`: 2026-12-21)
- **Key fields used:** `year`, `state_name`, `sub_series`, `metric`, `value`
- **Purpose:** Provides official state/national PHC shortfall and required baselines for the KPI panel.
