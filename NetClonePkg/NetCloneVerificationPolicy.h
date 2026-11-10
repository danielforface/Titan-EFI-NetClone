/* Mandatory operator choice. No-verify never disables structural / I/O checks. */
#ifndef NETCLONE_VERIFICATION_POLICY_H
#define NETCLONE_VERIFICATION_POLICY_H
#define NC_VERIFY_FAST 1u
#define NC_VERIFY_FULL 2u
static inline int NcVerifyValid(unsigned int V){ return V==NC_VERIFY_FAST || V==NC_VERIFY_FULL; }
static inline int NcVerifyEnabled(unsigned int V){ return V==NC_VERIFY_FULL; }
#endif
