/* x86_64 guest with classes the host runtime has never seen:
   TagusRoot (a root class), TagusSub (a guest subclass of TagusRoot), and
   TagusNS (a subclass of the host's NSObject).  The class registrar must
   recreate all three from __objc_classlist and hand their methods to the host
   as ABI callbacks. */
__attribute__((objc_root_class))
@interface TagusRoot {
    Class isa;
    long value;
}
- (long)add:(long)x;
@end
@implementation TagusRoot
- (long)add:(long)x { return x + 3; }
@end

@interface TagusSub : TagusRoot
- (long)twice:(long)x;
@end
@implementation TagusSub
- (long)twice:(long)x { return x * 2; }
@end

@interface NSObject { Class isa; }
- (long)base;
@end

@interface TagusNS : NSObject
- (long)plusOne:(long)x;
@end
@implementation TagusNS
- (long)plusOne:(long)x { return x + 1; }
@end

