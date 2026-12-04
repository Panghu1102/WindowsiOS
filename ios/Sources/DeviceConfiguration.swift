// SPDX-License-Identifier: GPL-2.0-or-later
import Metal
import UIKit

struct DeviceConfiguration {
    let physicalMemoryMB: UInt64
    let logicalCPUCount: Int
    let systemVersion: String
    let displayBounds: CGSize
    let displayScale: CGFloat
    let metalAvailable: Bool
    let isARM64: Bool
    let armLSEAvailable: Bool
    let armLSE2Available: Bool

    static var current: DeviceConfiguration {
        #if arch(arm64)
        let isARM64 = true
        #else
        let isARM64 = false
        #endif

        return DeviceConfiguration(
            physicalMemoryMB: ProcessInfo.processInfo.physicalMemory >> 20,
            logicalCPUCount: ProcessInfo.processInfo.processorCount,
            systemVersion: UIDevice.current.systemVersion,
            displayBounds: UIScreen.main.bounds.size,
            displayScale: UIScreen.main.scale,
            metalAvailable: MTLCreateSystemDefaultDevice() != nil,
            isARM64: isARM64,
            armLSEAvailable: winios_host_supports_lse(),
            armLSE2Available: winios_host_supports_lse2()
        )
    }

    var summary: String {
        "\(isARM64 ? "ARM64" : "unsupported CPU") · LSE/LSE2 \(armLSEAvailable && armLSE2Available ? "yes" : "no") · iOS \(systemVersion) · \(logicalCPUCount) logical CPUs · \(physicalMemoryMB) MiB RAM · \(Int(displayBounds.width))×\(Int(displayBounds.height)) pt @\(displayScale)× · Metal \(metalAvailable ? "yes" : "no")"
    }
}
