import SwiftUI
import UIKit

@main
struct AnyAspectRatioApp: App {
    init() {
        let bounds = UIScreen.main.bounds
        let device = UIDevice.current
        setenv("AAR_SCREEN_POINTS", "\(Int(bounds.width))x\(Int(bounds.height))", 1)
        setenv("AAR_DEVICE", device.model, 1)
        setenv("AAR_OS", "\(device.systemName) \(device.systemVersion)", 1)
    }

    var body: some Scene {
        WindowGroup {
            WebAppView()
                .background(Color(red: 0x0e / 255, green: 0x14 / 255, blue: 0x1b / 255))
        }
    }
}
