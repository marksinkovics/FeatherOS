#ifndef FEATHEROS_USER_AUTH_MIGRATION_FILES_H
#define FEATHEROS_USER_AUTH_MIGRATION_FILES_H

#include "user/auth/migration.h"

namespace FeatherOS::User::Auth
{

// RunMigration on the real files, with /etc/security-version, and the key read from the terminal
// on descriptor 0. For init, before it starts anything: no other process may change the tree
// meanwhile.
Migration MigrateDisk();

} // namespace FeatherOS::User::Auth

#endif
