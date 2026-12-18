#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef struct {
    BOOL connected;
    BOOL mapped_64mb_ok;
    int ext_pid;
    uint64_t ext_available_mb;
    uint64_t ext_footprint_mb;
    uint64_t main_footprint_after_mb;
    uint64_t main_available_after_mb;
    char error_msg[128];
} VictoryMemHostResult;

void victory_memhost_probe(void (^completion)(VictoryMemHostResult result));

NS_ASSUME_NONNULL_END
