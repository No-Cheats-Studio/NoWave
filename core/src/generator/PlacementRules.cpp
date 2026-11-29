// Placement rules of the material distribution (phase-2 plan 3.6; P2-05). See PlacementRules.h.
#include "generator/PlacementRules.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <glm/geometric.hpp>

namespace nowave::generator
{
namespace
{
constexpr int32_t kMaxGridCount = 1 << 30;
constexpr double kHeightTolerance = 1e-9; // metres, band limits

/** round(length / cell) clamped to [lo, hi]; lo for NaN. No overflow for huge input. */
int32_t roundedCount(double length, double cell, int32_t lo, int32_t hi) noexcept
{
    const double ratio = std::floor(length / cell + 0.5);
    if (!(ratio > static_cast<double>(lo)))
        return lo;
    if (ratio >= static_cast<double>(hi))
        return hi;
    return static_cast<int32_t>(ratio);
}

/** ceil(length / cell) (with a 1e-9 allowance against rounding) clamped to [lo, hi]. */
int32_t ceiledCount(double length, double cell, int32_t lo, int32_t hi) noexcept
{
    const double ratio = std::ceil(length / cell - 1e-9);
    if (!(ratio > static_cast<double>(lo)))
        return lo;
    if (ratio >= static_cast<double>(hi))
        return hi;
    return static_cast<int32_t>(ratio);
}

/** Rule value in micrometres (values are bounded by the room size, far below 2^63). */
int64_t quantized(double metres) noexcept
{
    return static_cast<int64_t>(std::llround(metres * 1e6));
}

struct Ranked
{
    int64_t value;
    uint64_t key;
    std::size_t index;
};

void sortRanked(std::vector<Ranked>& ranked)
{
    std::sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
        if (a.value != b.value)
            return a.value < b.value;
        if (a.key != b.key)
            return a.key < b.key;
        return a.index < b.index;
    });
}

bool wallAllowed(const PlacementSpec& placement, int32_t wall) noexcept
{
    return placement.walls.empty()
           || std::find(placement.walls.begin(), placement.walls.end(), wall) != placement.walls.end();
}

/** Cells (rows r0..r1-1, columns c0..c0+width-1 of `wall`, row-major from the bottom), or empty
 *  if one of them is missing or unavailable. */
std::vector<std::size_t> rectangleCells(const GridTopology& topology, std::span<const uint8_t> available,
                                        int32_t wall, int32_t c0, int32_t width, int32_t r0, int32_t r1)
{
    std::vector<std::size_t> cells;
    cells.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(r1 - r0));
    for (int32_t row = r0; row < r1; ++row)
        for (int32_t column = c0; column < c0 + width; ++column)
        {
            const std::ptrdiff_t cell = topology.cellAt(wall, column, row);
            if (cell < 0 || available[static_cast<std::size_t>(cell)] == 0)
                return {};
            cells.push_back(static_cast<std::size_t>(cell));
        }
    return cells;
}

std::vector<Candidate> groupCandidates(const GridTopology& topology, const ResolvedShare& share,
                                       std::span<const uint8_t> available, SplitMix64& random)
{
    const PlacementSpec& p = share.placement;
    const bool openings = p.rule == PlacementRule::Openings;
    std::vector<Candidate> groups;
    std::vector<Ranked> ranked;
    const std::span<const WallInfo> walls = topology.walls();
    for (std::size_t w = 0; w < walls.size(); ++w)
    {
        const int32_t wallIndex = static_cast<int32_t>(w);
        if (!wallAllowed(p, wallIndex))
            continue;
        const WallInfo& wall = walls[w];
        const int32_t columns = wall.columns;
        const int32_t rows = wall.rows;
        if (columns < 1 || rows < 1 || !(wall.lengthM > 0.0))
            continue;
        const double columnWidth = wall.lengthM / columns;
        const double rowHeight = topology.heightM() / rows;

        const int32_t width = roundedCount(p.panelWidthM, columnWidth, 1, columns);
        const int32_t height = roundedCount(p.panelHeightM, rowHeight, 1, rows);
        int32_t bottom = 0;
        int32_t first = 0;      // first usable column
        int32_t usable = columns;
        int32_t gap = 0;
        if (openings)
        {
            bottom = p.opening == OpeningKind::Door ? 0 : roundedCount(p.sillM, rowHeight, 0, rows);
            first = ceiledCount(p.cornerMarginM, columnWidth, 0, columns);
            usable = columns - 2 * first;
            gap = std::max(1, roundedCount(p.spacingM, columnWidth, 0, columns));
        }
        else
        {
            bottom = roundedCount(p.heightFromM, rowHeight, 0, rows);
            gap = p.spacingM > 0.0f ? roundedCount(p.spacingM, columnWidth, 1, columns) : 0;
        }
        if (bottom >= rows || usable < width)
            continue;
        const int32_t top = std::min(rows, bottom + height);
        const int32_t count = (usable + gap) / (width + gap);
        if (count < 1)
            continue;
        const int32_t start = first + (usable - (count * width + (count - 1) * gap)) / 2;

        for (int32_t k = 0; k < count; ++k)
        {
            const int32_t c0 = start + k * (width + gap);
            std::vector<std::size_t> cells = rectangleCells(topology, available, wallIndex, c0, width, bottom, top);
            if (cells.empty())
                continue;
            Candidate candidate;
            candidate.cells = std::move(cells);
            if (openings)
            {
                Opening opening;
                opening.kind = p.opening;
                opening.wall = wallIndex;
                const double u0 = gridLine(wall.lengthM, c0, columns);
                const double u1 = gridLine(wall.lengthM, c0 + width, columns);
                opening.centerAlongM = 0.5 * (u0 + u1);
                opening.widthM = u1 - u0;
                opening.bottomM = gridLine(topology.heightM(), bottom, rows);
                opening.heightM = gridLine(topology.heightM(), top, rows) - opening.bottomM;
                opening.materialIndex = share.materialIndex;
                candidate.opening = opening;
            }
            else
                candidate.rowLength = width;
            ranked.push_back({ 0, random.next(), groups.size() });
            groups.push_back(std::move(candidate));
        }
    }
    sortRanked(ranked);
    std::vector<Candidate> result;
    result.reserve(groups.size());
    for (const Ranked& r : ranked)
        result.push_back(std::move(groups[r.index]));
    return result;
}

std::vector<Candidate> cellCandidates(const GridTopology& topology, const ResolvedShare& share,
                                      std::span<const uint8_t> available, SplitMix64& random)
{
    const PlacementSpec& p = share.placement;
    const SurfaceGrid& grid = topology.grid();
    const bool onWalls = topology.isWallGrid();
    const double height = topology.heightM();
    const double bandFrom = p.heightFromM;
    const double bandTo = p.heightToM;
    const double bandMiddle = 0.5 * (bandFrom + bandTo);
    const int64_t period = std::max<int64_t>(1, p.gridPeriod);

    std::vector<Ranked> ranked;
    for (std::size_t i = 0; i < grid.cells.size(); ++i)
    {
        if (available[i] == 0)
            continue;
        const GridCell& cell = grid.cells[i];
        const WallInfo* wall = onWalls && cell.wall >= 0 && static_cast<std::size_t>(cell.wall) < topology.walls().size()
                                   ? &topology.walls()[static_cast<std::size_t>(cell.wall)]
                                   : nullptr;
        int64_t value = 0;
        switch (p.rule)
        {
            case PlacementRule::Band:
            {
                const double v = cell.center.y;
                if (!onWalls || v < bandFrom - kHeightTolerance || v > bandTo + kHeightTolerance)
                    continue;
                value = quantized(std::abs(v - bandMiddle));
                break;
            }
            case PlacementRule::Grid:
                value = ((static_cast<int64_t>(cell.column) + static_cast<int64_t>(cell.row)) % period + period) % period;
                break;
            case PlacementRule::Central:
            {
                const glm::dvec2 centre = wall != nullptr ? glm::dvec2(0.5 * wall->lengthM, 0.5 * height) : topology.centroid();
                value = quantized(glm::length(cell.center - centre));
                break;
            }
            case PlacementRule::Perimeter:
            {
                double distance = std::numeric_limits<double>::max();
                if (wall != nullptr)
                    distance = std::min({ cell.center.x, wall->lengthM - cell.center.x, cell.center.y,
                                          height - cell.center.y });
                else
                    for (const WallInfo& edge : topology.walls())
                        distance = std::min(distance, glm::dot(cell.center - edge.start, edge.inwardNormal));
                value = quantized(distance);
                break;
            }
            default:
                return {};
        }
        ranked.push_back({ value, random.next(), i });
    }
    sortRanked(ranked);
    std::vector<Candidate> result(ranked.size());
    for (std::size_t k = 0; k < ranked.size(); ++k)
        result[k].cells = { ranked[k].index };
    return result;
}
} // namespace

double gridLine(double extent, int32_t index, int32_t count) noexcept
{
    if (index <= 0)
        return 0.0;
    if (index >= count)
        return extent;
    return extent * static_cast<double>(index) / static_cast<double>(count);
}

GridSize horizontalGridSize(double minX, double maxX, double minZ, double maxZ, double patchSizeM) noexcept
{
    if (!(std::isfinite(minX) && std::isfinite(maxX) && std::isfinite(minZ) && std::isfinite(maxZ))
        || !(std::isfinite(patchSizeM) && patchSizeM > 0.0) || maxX < minX || maxZ < minZ)
        return {};
    return { ceiledCount(maxX - minX, patchSizeM, 1, kMaxGridCount), ceiledCount(maxZ - minZ, patchSizeM, 1, kMaxGridCount) };
}

int ruleOrder(PlacementRule rule) noexcept
{
    switch (rule)
    {
        case PlacementRule::Openings:
            return 0;
        case PlacementRule::Band:
            return 1;
        case PlacementRule::Panels:
            return 2;
        case PlacementRule::Grid:
            return 3;
        case PlacementRule::Central:
            return 4;
        case PlacementRule::Perimeter:
            return 5;
        case PlacementRule::Scatter:
            return 6;
        case PlacementRule::Fill:
            return 7;
    }
    return 7;
}

bool isWallRule(PlacementRule rule) noexcept
{
    return rule == PlacementRule::Band || rule == PlacementRule::Panels || rule == PlacementRule::Openings;
}

GridTopology::GridTopology(const SurfaceGrid& grid, std::span<const WallInfo> walls, double heightM)
    : grid_(grid), walls_(walls), heightM_(heightM)
{
    const std::size_t count = grid.cells.size();
    sorted_.reserve(count);
    double area = 0.0;
    for (std::size_t i = 0; i < count; ++i)
    {
        const GridCell& cell = grid.cells[i];
        sorted_.push_back({ cell.wall, cell.column, cell.row, i });
        centroid_ += cell.areaM2 * cell.center;
        area += cell.areaM2;
    }
    if (area > 0.0)
        centroid_ /= area;
    std::sort(sorted_.begin(), sorted_.end(), [](const Key& a, const Key& b) {
        if (a.wall != b.wall)
            return a.wall < b.wall;
        if (a.column != b.column)
            return a.column < b.column;
        if (a.row != b.row)
            return a.row < b.row;
        return a.cell < b.cell;
    });

    neighbourStart_.reserve(count + 1);
    neighbourList_.reserve(4 * count);
    const bool onWalls = isWallGrid();
    const int32_t wallCount = static_cast<int32_t>(walls_.size());
    for (std::size_t i = 0; i < count; ++i)
    {
        neighbourStart_.push_back(neighbourList_.size());
        const GridCell& cell = grid.cells[i];
        const auto add = [&](int32_t wall, int32_t column, int32_t row) {
            const std::ptrdiff_t n = cellAt(wall, column, row);
            if (n < 0 || static_cast<std::size_t>(n) == i)
                return;
            const std::size_t neighbour = static_cast<std::size_t>(n);
            const auto begin = neighbourList_.begin() + static_cast<std::ptrdiff_t>(neighbourStart_.back());
            if (std::find(begin, neighbourList_.end(), neighbour) == neighbourList_.end())
                neighbourList_.push_back(neighbour);
        };
        add(cell.wall, cell.column + 1, cell.row);
        add(cell.wall, cell.column - 1, cell.row);
        add(cell.wall, cell.column, cell.row + 1);
        add(cell.wall, cell.column, cell.row - 1);
        if (onWalls && wallCount >= 2 && cell.wall >= 0 && cell.wall < wallCount)
        {
            const WallInfo& wall = walls_[static_cast<std::size_t>(cell.wall)];
            if (cell.column == wall.columns - 1)
                add((cell.wall + 1) % wallCount, 0, cell.row);
            if (cell.column == 0)
            {
                const int32_t previous = (cell.wall + wallCount - 1) % wallCount;
                add(previous, walls_[static_cast<std::size_t>(previous)].columns - 1, cell.row);
            }
        }
    }
    neighbourStart_.push_back(neighbourList_.size());
}

std::ptrdiff_t GridTopology::cellAt(int32_t wall, int32_t column, int32_t row) const noexcept
{
    const auto it = std::lower_bound(sorted_.begin(), sorted_.end(), Key { wall, column, row, 0 },
                                     [](const Key& a, const Key& b) {
                                         if (a.wall != b.wall)
                                             return a.wall < b.wall;
                                         if (a.column != b.column)
                                             return a.column < b.column;
                                         return a.row < b.row;
                                     });
    if (it == sorted_.end() || it->wall != wall || it->column != column || it->row != row)
        return -1;
    return static_cast<std::ptrdiff_t>(it->cell);
}

std::span<const std::size_t> GridTopology::neighbours(std::size_t cell) const noexcept
{
    if (cell + 1 >= neighbourStart_.size())
        return {};
    return std::span<const std::size_t>(neighbourList_).subspan(neighbourStart_[cell],
                                                                 neighbourStart_[cell + 1] - neighbourStart_[cell]);
}

std::vector<Candidate> rankCandidates(const GridTopology& topology, const ResolvedShare& share,
                                      std::span<const uint8_t> available, SplitMix64& random)
{
    if (available.size() != topology.grid().cells.size())
        return {};
    switch (share.placement.rule)
    {
        case PlacementRule::Panels:
        case PlacementRule::Openings:
            return topology.isWallGrid() ? groupCandidates(topology, share, available, random) : std::vector<Candidate> {};
        case PlacementRule::Band:
        case PlacementRule::Grid:
        case PlacementRule::Central:
        case PlacementRule::Perimeter:
            return cellCandidates(topology, share, available, random);
        case PlacementRule::Scatter:
        case PlacementRule::Fill:
            break;
    }
    return {};
}
} // namespace nowave::generator
