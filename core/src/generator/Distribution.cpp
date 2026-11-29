// Material distribution over a surface grid (phase-2 plan 3.6; P2-05).
//
// Allocation: shares in the fixed rule order (PlacementRules.h: ruleOrder), list order within a
// rule. A share's target area is percent / 100 of the surface area. It takes its candidates best
// first while the excess after taking stays below the shortfall before taking
// (2 * assigned + area < 2 * target) and stops at the first candidate that fails, so the
// deviation is at most half a candidate. Panels may be finished with whole rows of the next panel;
// openings are taken as a whole.
// Tolerance per share (plan 3.6, decision P2-05-9 B): largest cell area / surface area * 100 + 0.5
// points, but at least half of the share's largest allocation unit (opening or panel) / surface
// area * 100; beyond it the warning "share_tolerance".
// Exhausted candidates (all used, and a free allowed cell could still be taken): the rest via
// scatter, with the warning "rule_exhausted". scatter: clusters of clusterCells cells grown
// breadth-first (random neighbour order) around seed cells in a random order.
// fill takes all remaining cells (a wall filter does not apply to fill). Without fill the rest
// goes to the first share in list order ("no_fill").
//
// Diagnostics: JSON pointers into the scene document (scene format 3.8), e.g.
// "/room/walls/2/placement/heightToM", so buildScene can pass them on. Errors fail the call;
// warnings are returned in DistributionResult::warnings (Result::diagnostics stays empty on
// success): "rule_exhausted", "rule_not_applicable" (wall rule on floor/ceiling: scatter),
// "walls_filter_ignored", "no_fill", "share_tolerance".
#include "generator/Distribution.h"

#include "generator/PlacementRules.h"
#include "material/MaterialFormat.h"

#include <nowave/generator/GeneratorLimits.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <numeric>
#include <string>

namespace nowave::generator
{
namespace
{
std::string surfacePath(SurfaceMask surface)
{
    switch (surface)
    {
        case Wall:
            return "/room/walls";
        case Floor:
            return "/room/floor";
        case Ceiling:
            return "/room/ceiling";
        default:
            return "/room/surface";
    }
}

std::string number(double value)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.4g", value);
    return buffer;
}

bool finiteAtLeast(float value, float lo) noexcept
{
    return std::isfinite(value) && value >= lo;
}

bool finitePositive(float value) noexcept
{
    return std::isfinite(value) && value > 0.0f;
}

/** Checks one share; appends errors. */
void validateShare(const ResolvedShare& share, const std::string& path, bool onWalls, std::size_t wallCount,
                   std::vector<Diagnostic>& errors)
{
    const PlacementSpec& p = share.placement;
    const int32_t rule = static_cast<int32_t>(p.rule);
    if (rule < static_cast<int32_t>(PlacementRule::Fill) || rule > static_cast<int32_t>(PlacementRule::Perimeter))
    {
        errors.push_back(Diagnostic::error("out_of_range", path + "/placement/rule", "unknown placement rule"));
        return;
    }
    if (!share.fill && !(std::isfinite(share.percent) && share.percent >= 0.0 && share.percent <= kMaxSharePercent))
        errors.push_back(Diagnostic::error("out_of_range", path + "/percent", "percent must be a number from 0 to 100"));

    const auto field = [&](bool ok, const char* name, const char* text) {
        if (!ok)
            errors.push_back(Diagnostic::error("out_of_range", path + "/placement/" + name, text));
    };
    switch (p.rule)
    {
        case PlacementRule::Band:
            field(finiteAtLeast(p.heightFromM, 0.0f), "heightFromM", "band start must be at least 0 m");
            // At the resolution of the scene writer, as in the material and scene parsers (R3-H2).
            field(std::isfinite(p.heightToM)
                      && material_format::canonicalNumber(p.heightToM)
                             > material_format::canonicalNumber(p.heightFromM),
                  "heightToM", "band end must lie above the band start");
            break;
        case PlacementRule::Panels:
            field(finitePositive(p.panelWidthM), "panelWidthM", "panel width must be positive");
            field(finitePositive(p.panelHeightM), "panelHeightM", "panel height must be positive");
            field(finiteAtLeast(p.heightFromM, 0.0f), "heightFromM", "panel start must be at least 0 m");
            field(finiteAtLeast(p.spacingM, 0.0f), "spacingM", "panel spacing must be at least 0 m");
            break;
        case PlacementRule::Openings:
            field(p.opening == OpeningKind::Window || p.opening == OpeningKind::Door, "opening", "unknown opening kind");
            field(finitePositive(p.panelWidthM), "panelWidthM", "opening width must be positive");
            field(finitePositive(p.panelHeightM), "panelHeightM", "opening height must be positive");
            field(finiteAtLeast(p.sillM, 0.0f), "sillM", "sill height must be at least 0 m");
            field(finiteAtLeast(p.cornerMarginM, 0.0f), "cornerMarginM", "corner margin must be at least 0 m");
            field(finiteAtLeast(p.spacingM, 0.0f), "spacingM", "opening spacing must be at least 0 m");
            break;
        case PlacementRule::Grid:
            field(p.gridPeriod >= 1, "gridPeriod", "grid period must be at least 1");
            break;
        case PlacementRule::Scatter:
            field(p.clusterCells >= 1, "clusterCells", "cluster size must be at least 1");
            break;
        case PlacementRule::Fill:
        case PlacementRule::Central:
        case PlacementRule::Perimeter:
            break;
    }
    if (onWalls)
        for (std::size_t k = 0; k < p.walls.size(); ++k)
            if (p.walls[k] < 0 || static_cast<std::size_t>(p.walls[k]) >= wallCount)
                errors.push_back(Diagnostic::error("out_of_range", path + "/placement/walls/" + std::to_string(k),
                                                   "wall index out of range"));
}

/** Greedy acceptance (plan 3.6): take while the excess after taking stays below the shortfall. */
bool accepts(double assigned, double area, double target) noexcept
{
    return 2.0 * assigned + area < 2.0 * target;
}

/** State of one distribute() call. */
class Allocator
{
public:
    Allocator(const GridTopology& topology, std::size_t shareCount, uint64_t seed)
        : topology_(topology),
          grid_(topology.grid()),
          random_(seed),
          owner_(topology.grid().cells.size(), -1),
          assigned_(shareCount, 0.0),
          largestUnit_(shareCount, 0.0)
    {
    }

    double assigned(std::size_t share) const noexcept { return assigned_[share]; }
    /** Area of the largest candidate a ranked rule offered to the share (0 if none). */
    double largestUnit(std::size_t share) const noexcept { return largestUnit_[share]; }
    const std::vector<int32_t>& owners() const noexcept { return owner_; }
    std::vector<Opening>& openings() noexcept { return openings_; }

    /** Free cells, restricted to the walls of `filter` on wall grids (empty filter = all). */
    std::vector<uint8_t> available(const std::vector<int32_t>& filter) const
    {
        std::vector<uint8_t> result(grid_.cells.size(), 0);
        for (std::size_t i = 0; i < grid_.cells.size(); ++i)
        {
            if (owner_[i] >= 0)
                continue;
            if (!filter.empty() && topology_.isWallGrid()
                && std::find(filter.begin(), filter.end(), grid_.cells[i].wall) == filter.end())
                continue;
            result[i] = 1;
        }
        return result;
    }

    void take(std::size_t cell, std::size_t share, std::vector<uint8_t>& available)
    {
        owner_[cell] = static_cast<int32_t>(share);
        assigned_[share] += grid_.cells[cell].areaM2;
        available[cell] = 0;
    }

    /** Ranked rule (band, panels, openings, grid, central, perimeter). Returns true if it stopped
     *  at a candidate that did not fit, false if the candidates ran out. */
    bool ranked(std::size_t share, const ResolvedShare& effective, double target, std::vector<uint8_t>& available)
    {
        const std::vector<Candidate> candidates = rankCandidates(topology_, effective, available, random_);
        std::vector<double> areas(candidates.size(), 0.0);
        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            for (const std::size_t cell : candidates[i].cells)
                areas[i] += grid_.cells[cell].areaM2;
            largestUnit_[share] = std::max(largestUnit_[share], areas[i]);
        }
        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            const Candidate& candidate = candidates[i];
            const double area = areas[i];
            if (accepts(assigned_[share], area, target))
            {
                for (const std::size_t cell : candidate.cells)
                    take(cell, share, available);
                if (candidate.opening)
                    openings_.push_back(*candidate.opening);
                continue;
            }
            if (candidate.rowLength > 0) // a partial panel in whole rows from the bottom
                for (std::size_t first = 0; first + static_cast<std::size_t>(candidate.rowLength) <= candidate.cells.size();
                     first += static_cast<std::size_t>(candidate.rowLength))
                {
                    double rowArea = 0.0;
                    for (std::size_t k = 0; k < static_cast<std::size_t>(candidate.rowLength); ++k)
                        rowArea += grid_.cells[candidate.cells[first + k]].areaM2;
                    if (!accepts(assigned_[share], rowArea, target))
                        break;
                    for (std::size_t k = 0; k < static_cast<std::size_t>(candidate.rowLength); ++k)
                        take(candidate.cells[first + k], share, available);
                }
            return true;
        }
        return false;
    }

    /** Scatter: clusters around seed cells in a random order. Same return value as ranked(). */
    bool scatter(std::size_t share, int32_t clusterCells, double target, std::vector<uint8_t>& available)
    {
        std::vector<std::size_t> order;
        for (std::size_t i = 0; i < available.size(); ++i)
            if (available[i] != 0)
                order.push_back(i);
        shuffle(order);
        const std::size_t clusterSize = static_cast<std::size_t>(std::max(1, clusterCells));
        std::deque<std::size_t> queue;
        std::vector<std::size_t> neighbours;
        for (const std::size_t seedCell : order)
        {
            if (available[seedCell] == 0)
                continue;
            if (!accepts(assigned_[share], grid_.cells[seedCell].areaM2, target))
                return true;
            take(seedCell, share, available);
            std::size_t size = 1;
            queue.assign(1, seedCell);
            while (!queue.empty() && size < clusterSize)
            {
                const std::size_t cell = queue.front();
                queue.pop_front();
                const std::span<const std::size_t> around = topology_.neighbours(cell);
                neighbours.assign(around.begin(), around.end());
                shuffle(neighbours);
                for (const std::size_t neighbour : neighbours)
                {
                    if (size >= clusterSize)
                        break;
                    if (available[neighbour] == 0)
                        continue;
                    if (!accepts(assigned_[share], grid_.cells[neighbour].areaM2, target))
                        return true;
                    take(neighbour, share, available);
                    ++size;
                    queue.push_back(neighbour);
                }
            }
        }
        return false;
    }

    /** True if a free allowed cell could still be taken by the share. */
    bool canTakeMore(std::size_t share, double target, const std::vector<uint8_t>& available) const
    {
        for (std::size_t i = 0; i < available.size(); ++i)
            if (available[i] != 0 && accepts(assigned_[share], grid_.cells[i].areaM2, target))
                return true;
        return false;
    }

    /** All cells without an owner go to `share`. */
    bool assignRest(std::size_t share)
    {
        bool any = false;
        for (std::size_t i = 0; i < owner_.size(); ++i)
            if (owner_[i] < 0)
            {
                owner_[i] = static_cast<int32_t>(share);
                assigned_[share] += grid_.cells[i].areaM2;
                any = true;
            }
        return any;
    }

private:
    void shuffle(std::vector<std::size_t>& values)
    {
        for (std::size_t i = values.size(); i > 1; --i) // Fisher-Yates with the unbiased below()
            std::swap(values[i - 1], values[static_cast<std::size_t>(random_.below(i))]);
    }

    const GridTopology& topology_;
    const SurfaceGrid& grid_;
    SplitMix64 random_;
    std::vector<int32_t> owner_;
    std::vector<double> assigned_;
    std::vector<double> largestUnit_;
    std::vector<Opening> openings_;
};
} // namespace

Result<DistributionResult> distribute(const SurfaceGrid& grid, std::span<const ResolvedShare> shares,
                                      std::span<const WallInfo> walls, double heightM, uint64_t seed)
{
    const std::string surface = surfacePath(grid.surface);
    const bool onWalls = grid.surface == Wall;
    const auto sharePath = [&](std::size_t i) { return surface + "/" + std::to_string(i); };

    if (shares.empty())
        return Result<DistributionResult>::failure(
            Diagnostic::error("no_shares", surface, "a surface needs at least one material share"));
    if (shares.size() > kMaxSharesPerSurface)
        return Result<DistributionResult>::failure(Diagnostic::error(
            "too_many_shares", surface, "at most " + std::to_string(kMaxSharesPerSurface) + " shares per surface"));

    std::vector<Diagnostic> errors;
    double percentSum = 0.0;          // exact, for the target of the fill share
    double canonicalPercentSum = 0.0; // at the writer's resolution, for the sum rule (R3-H2)
    std::ptrdiff_t fillShare = -1;
    for (std::size_t i = 0; i < shares.size(); ++i)
    {
        validateShare(shares[i], sharePath(i), onWalls, walls.size(), errors);
        if (shares[i].fill)
        {
            if (fillShare >= 0)
                errors.push_back(Diagnostic::error("multiple_fill", sharePath(i) + "/fill",
                                                   "only one share per surface can take the rest (fill)"));
            else
                fillShare = static_cast<std::ptrdiff_t>(i);
        }
        else if (std::isfinite(shares[i].percent))
        {
            percentSum += shares[i].percent;
            canonicalPercentSum += material_format::canonicalNumber(shares[i].percent);
        }
    }
    if (canonicalPercentSum > kMaxSharePercent + material_format::kPercentSumTolerance)
        errors.push_back(Diagnostic::error("percent_sum", surface,
                                           "the shares add up to " + number(percentSum) + " % (more than 100 %)"));

    double total = 0.0;
    double largestCell = 0.0;
    bool cellsValid = true;
    for (const GridCell& cell : grid.cells)
    {
        cellsValid = cellsValid && std::isfinite(cell.areaM2) && cell.areaM2 >= 0.0
                     && (!onWalls || (cell.wall >= 0 && static_cast<std::size_t>(cell.wall) < walls.size()));
        total += cell.areaM2;
        largestCell = std::max(largestCell, cell.areaM2);
    }
    if (!(total > 0.0) || !cellsValid)
        errors.push_back(Diagnostic::error("empty_surface", surface, "the surface grid has no valid area"));
    if (onWalls && !(std::isfinite(heightM) && heightM > 0.0))
        errors.push_back(Diagnostic::error("out_of_range", "/room/height", "room height must be positive"));
    if (!errors.empty())
    {
        Result<DistributionResult> failed;
        failed.diagnostics = std::move(errors);
        return failed;
    }

    DistributionResult result;
    const GridTopology topology(grid, walls, heightM);
    Allocator allocator(topology, shares.size(), seed);

    std::vector<std::size_t> order(shares.size());
    std::iota(order.begin(), order.end(), std::size_t { 0 });
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const int ra = shares[a].fill ? 8 : ruleOrder(shares[a].placement.rule);
        const int rb = shares[b].fill ? 8 : ruleOrder(shares[b].placement.rule);
        return ra < rb;
    });

    for (const std::size_t index : order)
    {
        const ResolvedShare& share = shares[index];
        if (share.fill)
            continue;
        const std::string path = sharePath(index);
        ResolvedShare effective = share;
        if (isWallRule(effective.placement.rule) && !onWalls)
        {
            result.warnings.push_back(Diagnostic::warning(
                "rule_not_applicable", path + "/placement/rule",
                std::string("rule \"") + std::string(toKey(share.placement.rule))
                    + "\" only applies to walls; the share is scattered instead"));
            effective.placement.rule = PlacementRule::Scatter;
        }
        if (!effective.placement.walls.empty() && !onWalls)
        {
            result.warnings.push_back(Diagnostic::warning("walls_filter_ignored", path + "/placement/walls",
                                                          "a wall filter has no effect on floor and ceiling"));
            effective.placement.walls.clear();
        }

        const double target = share.percent / 100.0 * total;
        std::vector<uint8_t> available = allocator.available(effective.placement.walls);
        const bool stopped = effective.placement.rule == PlacementRule::Scatter
                                 ? allocator.scatter(index, effective.placement.clusterCells, target, available)
                                 : allocator.ranked(index, effective, target, available);
        if (!stopped && allocator.canTakeMore(index, target, available))
        {
            result.warnings.push_back(Diagnostic::warning(
                "rule_exhausted", path + "/placement",
                "rule \"" + std::string(toKey(effective.placement.rule)) + "\" found too few cells ("
                    + number(allocator.assigned(index)) + " of " + number(target) + " m^2); the rest is scattered"));
            allocator.scatter(index, effective.placement.clusterCells, target, available);
        }
    }

    if (fillShare >= 0)
    {
        if (!shares[static_cast<std::size_t>(fillShare)].placement.walls.empty())
            result.warnings.push_back(Diagnostic::warning("walls_filter_ignored",
                                                          sharePath(static_cast<std::size_t>(fillShare)) + "/placement/walls",
                                                          "fill takes all remaining cells; the wall filter is ignored"));
        allocator.assignRest(static_cast<std::size_t>(fillShare));
    }
    else if (allocator.assignRest(0))
        result.warnings.push_back(Diagnostic::warning(
            "no_fill", surface, "no share has fill; the remaining cells keep the material of the first share"));

    const double cellTolerance = largestCell / total * 100.0 + 0.5;
    result.shares.reserve(shares.size());
    for (std::size_t i = 0; i < shares.size(); ++i)
    {
        ShareResult share;
        share.surface = grid.surface;
        share.materialIndex = shares[i].materialIndex;
        share.targetPercent = shares[i].fill ? std::max(0.0, 100.0 - percentSum) : shares[i].percent;
        share.achievedPercent = allocator.assigned(i) / total * 100.0;
        const double tolerance = std::max(cellTolerance, 0.5 * allocator.largestUnit(i) / total * 100.0);
        if (!shares[i].fill && std::abs(share.achievedPercent - share.targetPercent) > tolerance)
            result.warnings.push_back(Diagnostic::warning(
                "share_tolerance", sharePath(i),
                "achieved " + number(share.achievedPercent) + " % instead of " + number(share.targetPercent)
                    + " % (tolerance " + number(tolerance) + " points)"));
        result.shares.push_back(share);
    }

    result.cellMaterial.resize(grid.cells.size());
    const std::vector<int32_t>& owners = allocator.owners();
    for (std::size_t i = 0; i < owners.size(); ++i)
        result.cellMaterial[i] = shares[static_cast<std::size_t>(owners[i])].materialIndex;

    result.openings = std::move(allocator.openings());
    std::stable_sort(result.openings.begin(), result.openings.end(), [](const Opening& a, const Opening& b) {
        if (a.wall != b.wall)
            return a.wall < b.wall;
        return a.centerAlongM < b.centerAlongM;
    });

    Result<DistributionResult> done;
    done.value = std::move(result);
    return done;
}
} // namespace nowave::generator
