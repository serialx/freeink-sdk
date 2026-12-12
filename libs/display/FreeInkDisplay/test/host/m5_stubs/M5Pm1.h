#pragma once
namespace m5pm1 {
constexpr int REG_GPIO_FUNC0 = 0, REG_GPIO_MODE = 1, REG_GPIO_DRV = 2, REG_GPIO_OUT = 3, GPIO0 = 1;
inline void beginBus() {}
inline void applyBootPowerPolicy() {}
inline void updateReg(int, int, int) {}
}  // namespace m5pm1
