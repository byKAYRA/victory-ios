/* Adapted from camhoc/Madeira (GPL-3.0-or-later). */

#import <Foundation/Foundation.h>
#import <xpc/xpc.h>
#import <mach/mach.h>

extern kern_return_t mach_vm_map(vm_map_t target, mach_vm_address_t *address, mach_vm_size_t size,
                                 mach_vm_offset_t mask, int flags, mem_entry_name_port_t object,
                                 memory_object_offset_t offset, boolean_t copy, vm_prot_t cur_protection,
                                 vm_prot_t max_protection, vm_inherit_t inheritance);
extern kern_return_t mach_vm_deallocate(vm_map_t target, mach_vm_address_t address, mach_vm_size_t size);
extern kern_return_t mach_vm_allocate(vm_map_t target, mach_vm_address_t *address, mach_vm_size_t size, int flags);

typedef NS_ENUM(int, MHRegionKind) {
    MHRegionPlain = 0,
    MHRegionLedgerTagged = 1,
    MHRegionPurgeable = 2,
    MHRegionPurgeableAlloc = 3,
};

@protocol MHMemoryServer
- (void)statusWithReply:(void (^)(int pid, uint64_t footprint, uint64_t available))reply;
- (void)createRegion:(uint64_t)bytes kind:(int)kind touch:(BOOL)touch
               reply:(void (^)(xpc_object_t handle, int kr, uint64_t footprint, uint64_t available))reply;
- (void)exitWithReply:(void (^)(void))reply;
@end

@protocol MHMemoryClient
- (void)extensionReady:(int)pid available:(uint64_t)available;
@end

static inline NSXPCInterface *MHMemoryServerInterface(void) {
    NSXPCInterface *interface = [NSXPCInterface interfaceWithProtocol:@protocol(MHMemoryServer)];
    [interface setXPCType:XPC_TYPE_DICTIONARY forSelector:@selector(createRegion:kind:touch:reply:)
                 argumentIndex:0 ofReply:YES];
    return interface;
}
