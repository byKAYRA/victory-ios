#import "MemoryHostClient.h"
#import "MemoryHostProtocol.h"
#import <os/proc.h>
#import <string.h>

@interface NSExtension : NSObject
+ (nullable instancetype)extensionWithIdentifier:(NSString *)identifier error:(NSError **)error;
- (void)beginExtensionRequestWithInputItems:(nullable NSArray *)inputItems
                                 completion:(void (^ _Nullable)(id<NSCopying> _Nullable requestIdentifier, NSError * _Nullable error))completion;
@end

static uint64_t current_footprint_mb(void) {
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) != KERN_SUCCESS) return 0;
    return info.phys_footprint >> 20;
}

@interface VictoryMemHostBridge : NSObject <NSXPCListenerDelegate, MHMemoryClient>
@property (nonatomic, strong) NSXPCListener *listener;
@property (nonatomic, strong, nullable) NSXPCConnection *connection;
@property (nonatomic, strong, nullable) NSExtension *extension;
@property (nonatomic, copy, nullable) void (^onReady)(int pid, uint64_t available);
@end

@implementation VictoryMemHostBridge

- (BOOL)listener:(NSXPCListener *)listener shouldAcceptNewConnection:(NSXPCConnection *)newConnection {
    newConnection.exportedInterface = [NSXPCInterface interfaceWithProtocol:@protocol(MHMemoryClient)];
    newConnection.exportedObject = self;
    newConnection.remoteObjectInterface = MHMemoryServerInterface();
    self.connection = newConnection;
    [newConnection resume];
    return YES;
}

- (void)extensionReady:(int)pid available:(uint64_t)available {
    if (self.onReady) {
        void (^cb)(int, uint64_t) = self.onReady;
        self.onReady = nil;
        cb(pid, available);
    }
}

@end

static VictoryMemHostBridge *g_bridge = nil;

void victory_memhost_probe(void (^completion)(VictoryMemHostResult result)) {
    VictoryMemHostResult __block res;
    memset(&res, 0, sizeof(res));

    NSString *pluginPath = [NSBundle.mainBundle.builtInPlugInsPath stringByAppendingPathComponent:@"VictoryMemoryHost.appex"];
    NSBundle *pluginBundle = [NSBundle bundleWithPath:pluginPath];
    if (!pluginBundle) {
        snprintf(res.error_msg, sizeof(res.error_msg), "VictoryMemoryHost.appex not found");
        completion(res);
        return;
    }

    NSError *err = nil;
    NSExtension *ext = [NSExtension extensionWithIdentifier:pluginBundle.bundleIdentifier error:&err];
    if (!ext) {
        snprintf(res.error_msg, sizeof(res.error_msg), "NSExtension init failed: %s",
                 err.localizedDescription.UTF8String ?: "unknown");
        completion(res);
        return;
    }

    g_bridge = [VictoryMemHostBridge new];
    g_bridge.extension = ext;
    g_bridge.listener = [NSXPCListener anonymousListener];
    g_bridge.listener.delegate = g_bridge;
    [g_bridge.listener resume];

    __weak VictoryMemHostBridge *weakBridge = g_bridge;
    g_bridge.onReady = ^(int pid, uint64_t available) {
        res.connected = YES;
        res.ext_pid = pid;
        res.ext_available_mb = available >> 20;

        id<MHMemoryServer> server = (id<MHMemoryServer>)weakBridge.connection.remoteObjectProxy;
        uint64_t regionBytes = 64ULL << 20;
        [server createRegion:regionBytes kind:MHRegionPurgeableAlloc touch:YES
                       reply:^(xpc_object_t handle, int kr, uint64_t footprint, uint64_t extAvail) {
            res.ext_footprint_mb = footprint >> 20;
            res.ext_available_mb = extAvail >> 20;
            if (kr == KERN_SUCCESS && handle && xpc_get_type(handle) == XPC_TYPE_DICTIONARY) {
                mach_port_t entry = xpc_dictionary_copy_mach_send(handle, "entry");
                if (entry != MACH_PORT_NULL) {
                    mach_vm_address_t mapped = 0;
                    kern_return_t mkr = mach_vm_map(mach_task_self(), &mapped, regionBytes, 0,
                                                    VM_FLAGS_ANYWHERE, entry, 0, FALSE,
                                                    VM_PROT_READ | VM_PROT_WRITE,
                                                    VM_PROT_READ | VM_PROT_WRITE,
                                                    VM_INHERIT_NONE);
                    if (mkr == KERN_SUCCESS && mapped != 0) {
                        volatile uint8_t *p = (volatile uint8_t *)mapped;
                        res.mapped_64mb_ok = (p[0] == 0x5a && p[regionBytes - 1] == 0x5a);
                        mach_vm_deallocate(mach_task_self(), mapped, regionBytes);
                    } else {
                        snprintf(res.error_msg, sizeof(res.error_msg), "mach_vm_map kr=%d", mkr);
                    }
                    mach_port_deallocate(mach_task_self(), entry);
                }
            } else {
                snprintf(res.error_msg, sizeof(res.error_msg), "createRegion kr=%d", kr);
            }
            res.main_footprint_after_mb = current_footprint_mb();
            res.main_available_after_mb = os_proc_available_memory() >> 20;
            dispatch_async(dispatch_get_main_queue(), ^{
                completion(res);
            });
        }];
    };

    NSExtensionItem *item = [NSExtensionItem new];
    item.userInfo = @{ @"endpoint": g_bridge.listener.endpoint };
    [ext beginExtensionRequestWithInputItems:@[item] completion:^(id<NSCopying> reqId, NSError *reqErr) {
        if (reqErr) {
            dispatch_async(dispatch_get_main_queue(), ^{
                snprintf(res.error_msg, sizeof(res.error_msg), "beginExt err: %s",
                         reqErr.localizedDescription.UTF8String ?: "unknown");
                completion(res);
            });
        }
    }];
}
