#include <QString>
#include <QDebug>
#import <Foundation/Foundation.h>
#import <Security/Security.h>

namespace EasyTier {
static NSDictionary* item(const QString& account)
{
    return @{
        (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService : @"Moonlight V+ EasyTier",
        (__bridge id)kSecAttrAccount : account.toNSString()
    };
}

QByteArray keychainRead(const QString& account)
{
    @autoreleasepool {
        NSMutableDictionary* query = [NSMutableDictionary dictionaryWithDictionary:item(account)];
        query[(__bridge id)kSecReturnData] = @YES;
        CFTypeRef result = nullptr;
        if (SecItemCopyMatching((__bridge CFDictionaryRef)query, &result) != errSecSuccess)
            return {};
        QByteArray value = QByteArray::fromCFData((CFDataRef)result);
        CFRelease(result);
        return value;
    }
}

bool keychainWrite(const QString& account, const QByteArray& value)
{
    @autoreleasepool {
        NSDictionary* query = item(account);
        NSData* data = [NSData dataWithBytes:value.constData() length:value.size()];
        NSDictionary* update = @{ (__bridge id)kSecValueData : data };
        OSStatus status =
            SecItemUpdate((__bridge CFDictionaryRef)query, (__bridge CFDictionaryRef)update);
        if (status == errSecItemNotFound) {
            NSMutableDictionary* entry = [NSMutableDictionary dictionaryWithDictionary:query];
            [entry addEntriesFromDictionary:update];
            status = SecItemAdd((__bridge CFDictionaryRef)entry, nullptr);
        }
        if (status != errSecSuccess)
            qWarning() << "Failed to save EasyTier enrollment to Keychain" << status;
        return status == errSecSuccess;
    }
}

bool keychainRemove(const QString& account)
{
    @autoreleasepool {
        OSStatus status = SecItemDelete((__bridge CFDictionaryRef)item(account));
        if (status != errSecSuccess && status != errSecItemNotFound)
            qWarning() << "Failed to remove EasyTier enrollment from Keychain" << status;
        return status == errSecSuccess || status == errSecItemNotFound;
    }
}
}
