#include "synthesis/ReceiverDecorrelation.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace nowave
{
namespace
{
/**
 * Eigenvalues and eigenvectors of the symmetric n x n matrix a (row major) by cyclic Jacobi
 * rotations: afterwards a is diagonal (the eigenvalues) and the columns of v are the eigenvectors.
 * Only +, -, *, / and sqrt (correctly rounded), so every platform gets the same result.
 */
void symmetricEigen(std::vector<double>& a, std::vector<double>& v, std::size_t n)
{
    v.assign(n * n, 0.0);
    for (std::size_t i = 0; i < n; ++i)
        v[i * n + i] = 1.0;
    constexpr int kMaxSweeps = 64; // converges quadratically; n <= kMaxReceivers needs a handful
    for (int sweep = 0; sweep < kMaxSweeps; ++sweep)
    {
        double off = 0.0;
        for (std::size_t p = 0; p < n; ++p)
            for (std::size_t q = p + 1; q < n; ++q)
                off += a[p * n + q] * a[p * n + q];
        if (!(off > 1.0e-30)) // the entries are correlations, |a| <= 1
            return;
        for (std::size_t p = 0; p + 1 < n; ++p)
            for (std::size_t q = p + 1; q < n; ++q)
            {
                const double apq = a[p * n + q];
                if (std::abs(apq) < 1.0e-18)
                    continue;
                // Rotation J in the (p, q) plane with (J^T a J)_pq = 0 (smaller of the two angles).
                const double theta = (a[q * n + q] - a[p * n + p]) / (2.0 * apq);
                const double t = (theta >= 0.0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1.0));
                const double c = 1.0 / std::sqrt(t * t + 1.0);
                const double s = t * c;
                for (std::size_t k = 0; k < n; ++k)
                {
                    const double akp = a[k * n + p];
                    const double akq = a[k * n + q];
                    a[k * n + p] = c * akp - s * akq;
                    a[k * n + q] = s * akp + c * akq;
                }
                for (std::size_t k = 0; k < n; ++k)
                {
                    const double apk = a[p * n + k];
                    const double aqk = a[q * n + k];
                    a[p * n + k] = c * apk - s * aqk;
                    a[q * n + k] = s * apk + c * aqk;
                }
                for (std::size_t k = 0; k < n; ++k)
                {
                    const double vkp = v[k * n + p];
                    const double vkq = v[k * n + q];
                    v[k * n + p] = c * vkp - s * vkq;
                    v[k * n + q] = s * vkp + c * vkq;
                }
            }
    }
}
} // namespace

bool decorrelateReceivers(std::vector<std::vector<float>>& signals)
{
    std::vector<std::size_t> active;
    std::vector<double> energy;
    for (std::size_t i = 0; i < signals.size(); ++i)
    {
        double e = 0.0;
        for (const float s : signals[i])
            e += static_cast<double>(s) * static_cast<double>(s);
        if (e > 0.0 && std::isfinite(e))
        {
            active.push_back(i);
            energy.push_back(e);
        }
    }
    const std::size_t n = active.size();
    if (n < 2)
        return false;
    const std::size_t length = signals[active[0]].size();

    std::vector<double> r(n * n, 0.0);
    for (std::size_t p = 0; p < n; ++p)
    {
        r[p * n + p] = 1.0;
        const std::vector<float>& a = signals[active[p]];
        for (std::size_t q = p + 1; q < n; ++q)
        {
            const std::vector<float>& b = signals[active[q]];
            double dot = 0.0;
            for (std::size_t k = 0; k < length; ++k)
                dot += static_cast<double>(a[k]) * static_cast<double>(b[k]);
            const double rho = dot / std::sqrt(energy[p] * energy[q]);
            r[p * n + q] = rho;
            r[q * n + p] = rho;
        }
    }

    std::vector<double> lambda = r;
    std::vector<double> v;
    symmetricEigen(lambda, v, n);
    std::vector<double> t(n * n, 0.0);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j)
        {
            double sum = 0.0;
            for (std::size_t k = 0; k < n; ++k)
                sum += v[i * n + k] * v[j * n + k] / std::sqrt(std::max(lambda[k * n + k], kMinCorrelationEigenvalue));
            t[i * n + j] = sum;
        }

    // Energy of the new normalised signal j is (T R T)_jj: 1, or less where an eigenvalue was raised.
    std::vector<double> mix(n * n, 0.0);
    for (std::size_t j = 0; j < n; ++j)
    {
        double d = 0.0;
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t l = 0; l < n; ++l)
                d += t[i * n + j] * r[i * n + l] * t[l * n + j];
        if (!(d > 0.0))
            return false; // cannot happen for a correlation matrix; leave the signals untouched
        for (std::size_t i = 0; i < n; ++i)
            mix[i * n + j] = t[i * n + j] * std::sqrt(energy[j] / (energy[i] * d));
    }

    std::vector<double> sample(n);
    for (std::size_t k = 0; k < length; ++k)
    {
        for (std::size_t i = 0; i < n; ++i)
            sample[i] = signals[active[i]][k];
        for (std::size_t j = 0; j < n; ++j)
        {
            double sum = 0.0;
            for (std::size_t i = 0; i < n; ++i)
                sum += mix[i * n + j] * sample[i];
            signals[active[j]][k] = static_cast<float>(sum);
        }
    }
    return true;
}
} // namespace nowave
