#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Returns module.function(argument)'s str result, or an error text.
NSString *AARCallPython(NSString *module, NSString *function, NSString *argument);

NS_ASSUME_NONNULL_END
