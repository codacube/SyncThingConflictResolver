//#pragma execution_character_set( "utf-8" )

/*
* These have been set in ...\vcpkg\installed\x64-windows\include\spdlog\tweakme.h - might need to reset or set here
* when upgrading vcpkg and/or they would affect other projects
* They are needed for handing Windows filenames (wstring & wchar_t)
* Need to use spdlog[wchar]:x64-windows
*/
// I think this is used for logging to a file (from spdlog) etc
#define SPDLOG_WCHAR_FILENAMES
// An external version of fmt is used (for either for the UTF8/WCHAR support)
#define SPDLOG_FMT_EXTERNAL
// I think this is used by the log functions to support outputting wstrings etc
#define SPDLOG_WCHAR_TO_UTF8_SUPPORT

//spdlog::info(FMT_STRING(L"{}"), conflictFile); - use FMT_STRING() to validate the string at compile time


#include <iostream>
#include <fstream>       // ifstream / getHashForFile() func
#include <sstream>       // stringstream / getHashForFile() func
#include <filesystem>
#include <chrono>
//#include <cxxopts.hpp>   // cxxopts is from here: https://github.com/jarro2783/cxxopts, but I've installed via vcpkg
#include <openssl/evp.h> // For sha256 - installed via vcpkg
#include <docopt/docopt.h> // https://github.com/docopt/docopt.cpp
#include <spdlog/spdlog.h> // https://github.com/gabime/spdlog/blob/v1.x/example/example.cpp  https://github.com/gabime/spdlog

using namespace std;
namespace fs = std::filesystem;

// @TODO
// Use docopt
// - Cmd line args as stcr.exe -<opt> "path" (currently -p <path>)
// Rename to Syncthing-tools
// docopt: syncthing-tools fix_conflicts -v -ndr/--nodryrun (better name?)
// docopt: syncthing-tools cleanup_stversions -v -ndr/--nodryrun (better name?)

static const char USAGE[] =
R"(Syncthing Conflict Resolver - Recursively checks a path for sync-conflicts left behind by Syncthing.

    Usage:
      SyncThingConflictResolver [-fp=<db_path>] [-l=<log_path>]
      SyncThingConflictResolver (-h | --help)
      SyncThingConflictResolver (-v | --version)

    Options:
      -h --help             Display the help
      -f --fix              Fixes the sync-conflict files (renames or deletes if existing
                            is found). If flag is missing then it a dry run is performed
      -p --path=<path>      Specify a path, default is current dir [default: .]
      -l --log=<file>       Log the console output to a file [default: ./SyncThingConflictResolver.log]
      --version             Show the version number
)";


bool getHashForFile(std::wstring fileName, std::string &outHash);

int main(int argc, char *argv[])
{
	string _pathToScan;
	bool _fixConflictFiles, foundConflictFile;
	std::wstring conflictFile, sourceFile;
	std::string conflictHash, sourceHash;
	unsigned long filesScanned, filesConflictFound, filesDuplicate, filesDeleted, filesRenamed;

	// TODO - could set verbose level here
	spdlog::set_level(spdlog::level::debug); // Set global log level to debug
	// %i for time since last output
	spdlog::set_pattern("[%H:%M:%S.%e] [%^%5l%$] %v");

	// Help and Version are automatically displayed here, then exit
	std::map<std::string, docopt::value> args = docopt::docopt(USAGE,
		{ argv + 1, argv + argc },
		true,                              // show help if requested
		"SyncthingConflictResolver 0.1");  // version string

	_pathToScan = args["--path"].asString();
	_fixConflictFiles = args["--fix"].asBool();

	filesScanned = 0;
	filesConflictFound = 0;
	filesDuplicate = 0;
	filesDeleted = 0;
	filesRenamed = 0;

	// Get the start time
	auto startTime = chrono::steady_clock::now();

	// Output the program options
	spdlog::info("--------------------------");
	spdlog::info("Scanning path:    \"{}\"", (_pathToScan == "." ? fs::current_path().string() : _pathToScan));
	spdlog::info("Fix conflict files: {}", (_fixConflictFiles ? "Yes" : "No (performing dry run)"));
	spdlog::info("--------------------------");

	try
	{
		for (auto& curPath : fs::recursive_directory_iterator(_pathToScan))
		{
			filesScanned++;
			// Print something every 1000 files
			if ((filesScanned % 1000) == 0)
			{
				spdlog::info(FMT_STRING("Scanned {}"), filesScanned);
				//cout << flush; - not needed with spdlog - is flushed on deconstructor
			}

			foundConflictFile = false;
			conflictFile = curPath.path().wstring();

			// TODO Maybe .sync-conflict / ~ should be a user defined thing - this code is messy (hacked together)
			// Find .sync-conflict (a conflict in syncthing)
			size_t t = conflictFile.find(L".sync-conflict");
			if (t != string::npos)
			{
				filesConflictFound++;
				spdlog::info("--------------");
				spdlog::info("Found:");
				spdlog::info(FMT_STRING(L"{}"), conflictFile);
				sourceFile = conflictFile.substr(0, t);
				sourceFile += curPath.path().extension();
				foundConflictFile = true;
			}
			else
			{
				// Find ~ (a backup in syncthing, from .stversions)
				size_t t = conflictFile.find(L"~");
				if (t != string::npos)
				{
					filesConflictFound++;

					spdlog::info("--------------");
					spdlog::info("Found:");
					spdlog::info(L"{}", conflictFile);
					sourceFile = conflictFile.substr(0, t);
					sourceFile += curPath.path().extension();

					foundConflictFile = true;

					// Check if the source file exists, if it doesn't then rename the file back to original (if the -d flag set)
					if (fs::exists(sourceFile) == false)
					{
						if (_fixConflictFiles)
						{
							fs::rename(conflictFile, sourceFile);
							spdlog::info(L"- renamed to:");
							spdlog::info(L"{}", sourceFile);
						}
						else
						{
							spdlog::info(L"- (dry run) has no source file, can rename to:");
							spdlog::info(L"{}", sourceFile);
						}

						// Keep a count if it's been renamed, or can be renamed
						filesRenamed++;

						// We've handled the backup file that doesn't have a source file, so nothing else to do for this file, continue on
						foundConflictFile = false;
					}
				}
			}

			// Got a conflict file, source file etc, so check if same by comparing the hash of the source and conflict files
			if (foundConflictFile)
			{
				if (fs::exists(sourceFile))
				{
					spdlog::info(L"- found: {}", sourceFile);

					if (!getHashForFile(conflictFile, conflictHash))
					{
						spdlog::error(L"Unable to get hash for conflict file {}", conflictFile);
						return -1;
					}
					if (!getHashForFile(sourceFile, sourceHash))
					{
						spdlog::error(L"Unable to get hash for source file {}", sourceFile);
						return -1;
					}
					spdlog::info("- conflict Hash:  {}", conflictHash);
					spdlog::info("- source Hash:    {}", sourceHash);

					if (conflictHash == sourceHash)
					{
						spdlog::info("-- Files are the same");
						filesDuplicate++;
						if (_fixConflictFiles)
						{
							// _wremove is a Windows CRT function, std17 doesn't have a wide char remove
							if (_wremove(conflictFile.c_str()) == 0)
							{
								spdlog::info(L"-- deleted {}", conflictFile);
								filesDeleted++;
							}
							else
							{
								spdlog::error(L"Could not delete {}", conflictFile);
								return -1;
							}
						}
						else
						{
							spdlog::info(L"-- (dry run) would have deleted {}", conflictFile);
						}
					}
					else
					{
						spdlog::info("-- Files are different (true conflict)");
					}
				}
				else
				{
					spdlog::info("-- No source file found");
				}
			}
		}
	}
	catch (std::filesystem::filesystem_error &ex)
	{
		spdlog::error("{}", ex.what());
	}
	catch(std::exception &ex)
	{
		spdlog::error("{}", ex.what());
	}

	// Output the results

	if (filesScanned > 0)
	{
		cout << "\r\n";
		spdlog::info("----- END ------------------", filesScanned);
		spdlog::info("Scanned {} file(s), of which", filesScanned);
		spdlog::info("  - {} were sync conflicts", filesConflictFound);
		spdlog::info("  - {} were duplicates", filesDuplicate);
		spdlog::info("  - {} were deleted", filesDeleted);
		spdlog::info("  - {} can be/were renamed", filesRenamed);

		// Get the end time and work out how many seconds
		auto endTime = chrono::steady_clock::now();
		chrono::duration<double> elapsed_seconds = endTime - startTime;
		cout << "\r\n";
		spdlog::info("Elapsed time: {}s", elapsed_seconds.count());
	}



	return 0;
}

/*
Using OpenSSL EVP, so we can switch to another method other than sha256 in the future

https://stackoverflow.com/questions/2262386/generate-sha256-with-openssl-and-c
and https://www.openssl.org/docs/manmaster/man3/EVP_DigestInit.html

to read in bytes : https://www.technical-recipes.com/2014/using-openssl-sha-256-in-visual-c/
*/

bool getHashForFile(std::wstring fileName, std::string &outHash)
{
	bool success = false;

	std::string result;

	std::ifstream file(fileName, std::ios_base::binary);
	if (!file) {
		std::cout << "file open error" << std::endl;
		return "";
	}

	EVP_MD_CTX* context = EVP_MD_CTX_new();
	if (context != NULL)
	{
		if (EVP_DigestInit_ex(context, EVP_sha256(), NULL))
		{
			/*
				I currently don't know enough about filestreams.  I tried using a filestream.read() but it 
				wouldn't read the end bytes.  Could try an example from here:
				https://stackoverflow.com/questions/918676/generate-sha-hash-in-c-using-openssl-libraryuses
				
				uses this method:
				
				// Read file and update calculated SHA
				char buf[K_READ_BUF_SIZE];
				std::ifstream file(filename, std::ifstream::binary);
				while (file.good())
				{
					file.read(buf, sizeof(buf));
					if(!SHA256_Update(&context, buf, file.gcount()))
					{
						return std::nullopt;
					}
				}
			*/

			const unsigned int block_size = 8192; // To avoid triggering a warning, do not exceed 16384 of stack space (could use ptr for bigger block of memory)
			char buffer[block_size];
			while (!file.eof())
			{
				file.peek(); // needs this because of the buffering.
				const auto n = file.readsome(buffer, block_size);
				// #### Have a 'progress bar' here, like I did with the python program
				if (file)
					EVP_DigestUpdate(context, buffer, static_cast<size_t>(n));
//				else
//					throw std::runtime_error("error reading file '" + path + "'");
			}

			int i = 0;
			unsigned char hash[EVP_MAX_MD_SIZE];
			unsigned int lengthOfHash = 0;
			if (EVP_DigestFinal_ex(context, hash, &lengthOfHash))
			{
				// Transform byte array to string
				std::stringstream ss;
				for (unsigned int i = 0; i < lengthOfHash; ++i)
				{
					ss << std::hex << std::setw(2) << std::setfill('0') << (int)hash[i];
				}

				outHash = ss.str();
				success = true;
			}
		}

		EVP_MD_CTX_free(context);
	}
	
	return success;
}



/* OpenSLL example
From: https://stackoverflow.com/questions/918676/generate-sha-hash-in-c-using-openssl-library

static const int K_READ_BUF_SIZE{ 1024 * 16 };

std::optional<std::string> CalcSha256(std::string filename)
{
	// Initialize openssl
	SHA256_CTX context;
	if(!SHA256_Init(&context))
	{
		return std::nullopt;
	}

	// Read file and update calculated SHA
	char buf[K_READ_BUF_SIZE];
	std::ifstream file(filename, std::ifstream::binary);
	while (file.good())
	{
		file.read(buf, sizeof(buf));
		if(!SHA256_Update(&context, buf, file.gcount()))
		{
			return std::nullopt;
		}
	}

	// Get Final SHA
	unsigned char result[SHA256_DIGEST_LENGTH];
	if(!SHA256_Final(result, &context))
	{
		return std::nullopt;
	}

	// Transform byte-array to string
	std::stringstream shastr;
	shastr << std::hex << std::setfill('0');
	for (const auto &byte: result)
	{
		shastr << std::setw(2) << (int)byte;
	}
	return shastr.str();
}

*/
