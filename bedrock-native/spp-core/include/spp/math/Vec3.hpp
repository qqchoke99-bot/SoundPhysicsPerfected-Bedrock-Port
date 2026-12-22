#pragma once
#include <cmath>

namespace spp::math {
struct Vec3 {
    double x{0.0}, y{0.0}, z{0.0};
    constexpr Vec3() = default;
    friend constexpr bool operator==(const Vec3&,const Vec3&)=default;
    constexpr Vec3(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}
    constexpr Vec3 operator+(const Vec3& v) const { return {x+v.x,y+v.y,z+v.z}; }
    constexpr Vec3 operator-(const Vec3& v) const { return {x-v.x,y-v.y,z-v.z}; }
    constexpr Vec3 operator*(double s) const { return {x*s,y*s,z*s}; }
    constexpr Vec3 operator/(double s) const { return {x/s,y/s,z/s}; }
    constexpr Vec3& operator+=(const Vec3& v) { x+=v.x; y+=v.y; z+=v.z; return *this; }
    constexpr double dot(const Vec3& v) const { return x*v.x+y*v.y+z*v.z; }
    constexpr double lengthSquared() const { return dot(*this); }
    double length() const { return std::sqrt(lengthSquared()); }
    double distance(const Vec3& v) const { return (*this-v).length(); }
    bool finite() const { return std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z); }
    Vec3 normalized(double epsilon=1.0e-12) const {
        const double n=length();
        return (std::isfinite(n)&&n>epsilon) ? (*this/n) : Vec3{};
    }
};
inline constexpr Vec3 operator*(double s, const Vec3& v) { return v*s; }
} // namespace spp::math
