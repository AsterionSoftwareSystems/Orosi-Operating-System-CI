// SPDX-License-Identifier: GPL-3.0-or-later
// Certificates (Orosi): certmgr.msc / certlm.msc with the Windows 11 look on the console frame: the logical store tree,
// the certificate list columns, the per-node Action menu, Find Certificates, certificate Properties, View Options.
#pragma once
#include "console.hpp"
#include <wincrypt.h>
namespace orosi::certmgr {
// Console command ids 550-569 (management-renaissance/ID-RANGES.md, Certificates block)
enum Command { Open=550,FindCertificates,Import,Export,Cut,Copy,Delete,Properties,ViewOptions,HelpTopics,About,Paste };
struct StoreInfo{const wchar_t* system;const wchar_t* title;};
const std::vector<StoreInfo>& stores(bool machine);                 // the logical stores Windows 11 lists, in its order
unsigned contents(const Target&,const wchar_t* system);              // 1: certificates, 2: revocation lists (the tree children of a store)
Text storeTitle(const Text& system,bool machine);
HMENU menu();                                                        // resource 160: File / Action / View / Help
std::vector<const wchar_t*> columns(const Text& category);           // root, store:X, X (certificates), crl:X
Text status(const Text& category,size_t count,bool machine);         // "<store> store contains N certificates."
Text windowTitle(const std::vector<NavNode>&,size_t navIndex,bool machine); // certmgr - [Certificates - Current User\...]
const wchar_t* hint(int id);                                         // status bar text while a menu item is highlighted
HICON icon(int index,int cx);                                        // cryptui small icons: 0 certificate, 1 revocation list, 2 trust list
using Hashes=std::vector<std::vector<BYTE>>;
Hashes readOnlyCertificates(const Target&,const wchar_t* system);  // SHA1 of the certificates this process cannot change (physical store not writable): Status R
Row certificateRow(PCCERT_CONTEXT,const wchar_t* system,const Hashes* readOnly=nullptr); // Issued To, Issued By, Expiration Date, Intended Purposes, Friendly Name, Status (R), Certificate Template
Row crlRow(PCCRL_CONTEXT,const wchar_t* system);                    // Issued By, Effective Date, Next Update
void openCertificate(HWND owner,const Target&,const Row&);           // Open: the Certificate dialog (cryptui)
bool importWizard(HWND owner,const Target&,const Text& category);    // All Tasks > Import... into the node's store: true when it may have changed
void exportWizard(HWND owner,const Target&,const Row&);              // All Tasks > Export...
bool deleteCertificate(HWND owner,const Target&,const Row&);         // Delete with the warning: true when deleted
void copyRow(const Row&);                                            // Copy: the row as tab separated text on the Clipboard
void cutOrCopy(const Target&,const Row&,bool cut);                   // Cut / Copy: the text plus the certificate itself (Orosi.Certificate format) for Paste
bool pasteAvailable();                                               // a cut or copied certificate is on the Clipboard
bool paste(HWND owner,const Target&,const Text& category);           // Paste into the node's store (a cut certificate leaves its store): true when the store changed
const wchar_t* tooltip(int id);                                      // toolbar: Cut, Copy, Delete, Properties
bool propertiesDialog(HWND owner,const Target&,const Row&);          // Properties sheet: General (162), Cross-Certificates (165), OCSP (166), Extended Validation (167); 168 entry box
void findDialog(HWND owner,const Target&);                           // Find Certificates (161)
bool viewOptionsDialog(HWND owner,Target&);                          // View Options (163): true when the tree must rebuild
}
