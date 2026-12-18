#pragma once
#ifdef __OBJC__
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#if defined(__IPHONE_OS_VERSION_MAX_ALLOWED) && __IPHONE_OS_VERSION_MAX_ALLOWED < 170000

@protocol MTLAllocation <NSObject>
@optional
@property (readonly) NSUInteger allocatedSize;
@end

@protocol MTLResidencySet <NSObject>
@optional
@property (readonly, nonnull) id<MTLDevice> device;
@property (readonly, nullable) NSString *label;
@property (readonly) uint64_t allocatedSize;
- (void)requestResidency;
- (void)endResidency;
- (void)addAllocation:(nonnull id<MTLAllocation>)allocation;
- (void)addAllocations:(const id<MTLAllocation> _Nonnull[_Nonnull])allocations count:(NSUInteger)count;
- (void)removeAllocation:(nonnull id<MTLAllocation>)allocation;
- (void)removeAllocations:(const id<MTLAllocation> _Nonnull[_Nonnull])allocations count:(NSUInteger)count;
- (void)removeAllAllocations;
- (BOOL)containsAllocation:(nonnull id<MTLAllocation>)anAllocation;
@property (readonly, copy, nonnull) NSArray<id<MTLAllocation>> *allAllocations;
@property (readonly) NSUInteger allocationCount;
- (void)commit;
@end

@interface MTLResidencySetDescriptor : NSObject <NSCopying>
@property (copy, nullable) NSString *label;
@property (nonatomic) NSUInteger initialCapacity;
@end

typedef NS_ENUM(NSInteger, MTLBufferSparseTier) {
    MTLBufferSparseTierNone = 0,
    MTLBufferSparseTier1 = 1,
};

typedef NS_ENUM(NSInteger, MTLTextureSparseTier) {
    MTLTextureSparseTierNone = 0,
    MTLTextureSparseTier1 = 1,
    MTLTextureSparseTier2 = 2,
};

typedef NS_ENUM(NSInteger, MTLShaderValidation) {
    MTLShaderValidationDefault = 0,
    MTLShaderValidationEnabled = 1,
    MTLShaderValidationDisabled = 2,
};

typedef NS_ENUM(NSInteger, MTLMathMode) {
    MTLMathModeSafe = 0,
    MTLMathModeRelaxed = 1,
    MTLMathModeFast = 2,
};

typedef NS_ENUM(NSInteger, MTLMathFloatingPointFunctions) {
    MTLMathFloatingPointFunctionsFast = 0,
    MTLMathFloatingPointFunctionsPrecise = 1,
};

static const MTLDataType MTLDataTypeBFloat  = (MTLDataType)121;
static const MTLDataType MTLDataTypeBFloat2 = (MTLDataType)122;
static const MTLDataType MTLDataTypeBFloat3 = (MTLDataType)123;
static const MTLDataType MTLDataTypeBFloat4 = (MTLDataType)124;

static const NSUInteger MTLAttributeStrideStatic = NSUIntegerMax;

@interface NSObject (NMV2Ios16ResidencyCompat)
- (void)useResidencySet:(nonnull id<MTLResidencySet>)residencySet;
- (void)useResidencySets:(const id<MTLResidencySet> _Nonnull[_Nonnull])residencySets count:(NSUInteger)count;
@end

#define MTLFunctionReflection NSObject

#endif
#endif
