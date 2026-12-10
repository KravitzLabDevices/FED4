#include "FED4.h"

// This chip does not like SPI.beginTransaction(SPISettings(SHARPMEM_SPI_FREQ, LSBFIRST, SPI_MODE0));
// SPI will stop working. The display can operate on SPI_MODE0, just LSBFIRST.
// So we need to set the bit order to MSBFIRST for SD operations.

/********************************************************
 * SD Card Functions
 ********************************************************/

/**
 * Initializes the SD card
 * @return true if successful, false otherwise
 */
bool FED4::initializeSD()
{
    // Ensure display CS is deselected first (display uses LOW when inactive)
    pinMode(DISPLAY_CS, OUTPUT);
    digitalWrite(DISPLAY_CS, LOW);
    
    // Ensure SD CS is high (inactive)
    pinMode(SD_CS, OUTPUT);
    digitalWrite(SD_CS, HIGH);
    
    // Small delay to allow SPI bus to stabilize after display operations
    delay(20);

    // Some cards (especially on cold boot) are sensitive to SPI state and clock speed.
    // We start slow, fully reset SPI between attempts, then ramp up.
    static const uint32_t kInitSpeedsHz[] = {
        400000,   // conservative first attempt
        1000000,  // moderate retry
        4000000   // normal speed
    };
    const int maxRetries = (int)(sizeof(kInitSpeedsHz) / sizeof(kInitSpeedsHz[0]));

    for (int attempt = 0; attempt < maxRetries; attempt++)
    {
        // Ensure CS pins are in correct state before each attempt
        digitalWrite(DISPLAY_CS, LOW); // Display deselected (inactive)
        digitalWrite(SD_CS, HIGH);     // SD deselected (inactive)
        delay(2);

        // Cold-boot stabilization time (helps cards that need power/oscillator settle)
        if (attempt == 0)
        {
            delay(250);
        }

        // Fully reset SPI between attempts so SD starts from a clean bus state
        SPI.end();
        delay(10);
        SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);

        // Ensure SPI is in the correct state for SD card
        // Reset bit order to MSBFIRST (display uses LSBFIRST)
        SPI.setBitOrder(MSBFIRST);
        SPI.setDataMode(SPI_MODE0);

        const uint32_t speedHz = kInitSpeedsHz[attempt];
        Serial.printf("SD init attempt %d/%d @ %lu Hz...\n", attempt + 1, maxRetries, (unsigned long)speedHz);

        if (SD.begin(SD_CS, SPI, speedHz))
        {
            delay(5);

            const uint8_t cardType = SD.cardType();
            if (cardType == CARD_NONE)
            {
                Serial.printf("SD.begin ok but cardType=CARD_NONE (attempt %d)\n", attempt + 1);
                SD.end();
            }
            else if (SD.exists("/"))
            {
                createMetaJson(); // Ensure meta.json exists
                Serial.printf("SD card initialized successfully on attempt %d\n", attempt + 1);
                return true;
            }
            else
            {
                Serial.printf("SD card initialized but root directory not accessible (attempt %d)\n", attempt + 1);
                SD.end();
            }
        }
        else
        {
            Serial.printf("SD card initialization attempt %d failed\n", attempt + 1);
        }

        // Cooldown before retry
        SD.end();
        delay(150);
    }

    Serial.println("SD card initialization failed after all retries");
    return false;
}

/**
 *  s the meta.json file with default structure if it doesn't exist
 * Default structure:
 * {
 *     "subject": {
 *         "id": "",
 *         "sex": "",
 *         "strain": ""
 *     },
 *     "fed": {
 *         "program": ""
 *     }
 * }
 * @return true if successful or file already exists, false if creation failed
 */
bool FED4::createMetaJson()
{
    SPI.setBitOrder(MSBFIRST);
    digitalWrite(SD_CS, LOW); // Select SD card for operation

    // Check if file already exists
    if (SD.exists(META_FILE))
    {
        digitalWrite(SD_CS, HIGH);
        return true;
    }

    // Create the JSON document
    const size_t capacity = JSON_OBJECT_SIZE(2) + // For "subject" and "fed"
                            JSON_OBJECT_SIZE(2) + // For "id" and "sex" under "subject"
                            JSON_OBJECT_SIZE(1) + // For "program" under "fed"
                            60;                   // Extra space for strings
    DynamicJsonDocument doc(capacity);

    // Create the structure
    JsonObject subject = doc.createNestedObject("subject");
    subject["id"] = "";
    subject["sex"] = "";
    subject["strain"] = "";
    subject["age"] = "";

    JsonObject fed = doc.createNestedObject("fed");
    fed["program"] = "";

    // Open file for writing
    File metaFile = SD.open(META_FILE, FILE_WRITE);
    if (!metaFile)
    {
        digitalWrite(SD_CS, HIGH);
        Serial.println("Failed to create meta.json");
        return false;
    }

    // Write the JSON structure
    bool success = serializeJson(doc, metaFile) > 0;
    metaFile.close();

    digitalWrite(SD_CS, HIGH); // Deselect after operations

    if (success)
    {
        Serial.println("Created meta.json with default structure");
    }
    else
    {
        Serial.println("Failed to write to meta.json");
    }

    return success;
}

/**
 * Creates a new log file with headers
 * @return true if successful, false if failed
 */
bool FED4::createLogFile()
{
    DateTime now = rtc.now();
    char idStr[5];
    int mouseIdValue = mouseId.toInt();  // Convert String to int
    if (mouseIdValue <= 0) {
        mouseIdValue = 0;
    }
    snprintf(idStr, sizeof(idStr), "%04d", mouseIdValue);
    char baseFilename[50];
    int fileNumber = -1; // Use -1 to indicate "not found yet"
    int incompleteFileNumber = -1; // Track any incomplete file we find
    
    // Helper to display filename - we'll call this as soon as we know the file number
    // This shows the filename during file creation, making it visible longer

    // Just change bit order for SD operations before file operations
    SPI.setBitOrder(MSBFIRST);
    digitalWrite(SD_CS, LOW);

    // First, scan backwards from 99 to find the highest existing file number
    // This is much faster when there are many files - we find the end quickly
    int highestExisting = -1;
    for (int i = 99; i >= 0; i--) {
        snprintf(baseFilename, sizeof(baseFilename), "/FED4_%s_%04d%02d%02d_%02d.CSV",
                 idStr, now.year(), now.month(), now.day(), i);
        
        if (SD.exists(baseFilename)) {
            highestExisting = i;
            break; // Found the highest existing file
        }
    }

    // Now search forward from highestExisting+1 (or 0 if none found) for a free slot
    // Also check files for incomplete ones we can reuse
    int searchStart = (highestExisting >= 0) ? highestExisting + 1 : 0;
    int searchEnd = 100;
    
    // Check for incomplete files while searching
    for (int i = searchStart; i < searchEnd; i++) {
        snprintf(baseFilename, sizeof(baseFilename), "/FED4_%s_%04d%02d%02d_%02d.CSV",
                 idStr, now.year(), now.month(), now.day(), i);
        
        // Check if file exists
        if (!SD.exists(baseFilename)) {
            fileNumber = i; // Found a free slot
            // Display filename immediately so it shows during file creation
            char displayBuffer[15];
            int yearLast2 = now.year() % 100;
            snprintf(displayBuffer, sizeof(displayBuffer), "%02d%02d%02d_%02d.csv",
                     now.month(), now.day(), yearLast2, fileNumber);
            displayInitStatus(displayBuffer);
            break; // Prefer free slot, stop searching
        }
        
        // File exists, check if it's small enough to be incomplete
        File dataFile = SD.open(baseFilename, FILE_READ);
        if (!dataFile) {
            continue;
        }
        
        // Get file size first - much faster than reading entire file
        size_t fileSize = dataFile.size();
        dataFile.close();
        
        // If file is larger than ~1000 bytes, it definitely has more than 5 lines, skip it
        // (CSV header + 5 data lines would be ~400-600 bytes typically)
        if (fileSize > 1000) {
            continue;
        }
        
        // File is small, check line count to see if it's incomplete
        dataFile = SD.open(baseFilename, FILE_READ);
        if (!dataFile) {
            continue;
        }
        
        int lineCount = 0;
        while (dataFile.available()) {
            if (dataFile.read() == '\n') {
                lineCount++;
            }
        }
        dataFile.close();
                
        if (lineCount <= 5) {
            // Found an incomplete file - remember it but keep searching for a free slot
            if (incompleteFileNumber < 0) {
                incompleteFileNumber = i;
            }
        }
    }
    
    // Use incomplete file if we didn't find a free slot
    if (fileNumber < 0 && incompleteFileNumber >= 0) {
        fileNumber = incompleteFileNumber;
        snprintf(baseFilename, sizeof(baseFilename), "/FED4_%s_%04d%02d%02d_%02d.CSV",
                 idStr, now.year(), now.month(), now.day(), fileNumber);
        
        // Display filename immediately so it shows during file operations
        char displayBuffer[15];
        int yearLast2 = now.year() % 100;
        snprintf(displayBuffer, sizeof(displayBuffer), "%02d%02d%02d_%02d.csv",
                 now.month(), now.day(), yearLast2, fileNumber);
        displayInitStatus(displayBuffer);
        
        // Delete the incomplete file
        if (SD.remove(baseFilename)) {
            Serial.print("Removed incomplete file: ");
            Serial.println(baseFilename);
            // Verify it's actually gone
            if (!SD.exists(baseFilename)) {
                // File removed successfully, will create new one below
            } else {
                Serial.println("Warning: File still exists after remove");
                // Still try to use it
            }
        } else {
            Serial.print("Failed to remove incomplete file: ");
            Serial.println(baseFilename);
            // Still try to use it
        }
    }
    
    // Fallback: if no file found and no incomplete file, start from 0
    if (fileNumber < 0) {
        fileNumber = 0;
        snprintf(baseFilename, sizeof(baseFilename), "/FED4_%s_%04d%02d%02d_%02d.CSV",
                 idStr, now.year(), now.month(), now.day(), fileNumber);
        // Display filename for fallback case too
        char displayBuffer[15];
        int yearLast2 = now.year() % 100;
        snprintf(displayBuffer, sizeof(displayBuffer), "%02d%02d%02d_%02d.csv",
                 now.month(), now.day(), yearLast2, fileNumber);
        displayInitStatus(displayBuffer);
    }

    digitalWrite(SD_CS, HIGH); // Deselect after file checks

    // Copy final filename to class member - ensure null termination
    strncpy(filename, baseFilename, sizeof(filename) - 1);
    filename[sizeof(filename) - 1] = '\0';

    // Filename is already displayed above (during file search), so it shows longer
    // Only print to serial for debugging
    Serial.print("Generated filename: ");
    Serial.println(filename);

    // Just change bit order for SD operations
    SPI.setBitOrder(MSBFIRST);
    digitalWrite(SD_CS, LOW);

    // If file somehow still exists, try to remove it one more time
    if (SD.exists(filename)) {
        Serial.print("File already exists, attempting to remove: ");
        Serial.println(filename);
        if (!SD.remove(filename)) {
            digitalWrite(SD_CS, HIGH);
            Serial.println("Failed to remove existing file");
            filename[0] = '\0';
            return false;
        }
        delay(10); // Give SD card time to complete deletion
    }

    // Create new file and write headers
    File dataFile = SD.open(filename, FILE_WRITE);
    if (!dataFile)
    {
        digitalWrite(SD_CS, HIGH);
        Serial.println("WARNING: Failed to create log file - could not open file for writing");
        Serial.print("  Attempted filename: ");
        Serial.println(filename);
        filename[0] = '\0'; // Set filename to empty string on failure
        return false;
    }

    // Write CSV headers
    dataFile.print("DateTime,ElapsedSeconds,ESP32_UID,MouseID,Sex,Strain,LibraryVer,Program,FR,");
    dataFile.print("Event,PelletCount,LeftCount,RightCount,CenterCount,BlockPelletCount,BlockPokeCount,RetrievalTime,PokeDuration,DispenseError,MotorTurns,Activity,");
    dataFile.println("Temperature,Humidity,Pressure,GasResistance,Lux,White,FreeHeap,HeapSize,MinFreeHeap,WakeCount,BatteryVoltage,BatteryPercent");
    
    dataFile.flush();  // Force write to SD card
    
    // Check if there were any write errors
    if (dataFile.getWriteError()) {
        Serial.println("WARNING: Failed to write headers to log file");
        Serial.print("  Filename: ");
        Serial.println(filename);
        dataFile.close();
        SD.remove(filename);  // Remove the incomplete file
        digitalWrite(SD_CS, HIGH);
        filename[0] = '\0';
        return false;
    }
    
    dataFile.close();
    
    // Verify the file was created and has content
    dataFile = SD.open(filename, FILE_READ);
    if (!dataFile) {
        Serial.println("WARNING: Log file creation verification failed - file not readable");
        Serial.print("  Filename: ");
        Serial.println(filename);
        digitalWrite(SD_CS, HIGH);
        filename[0] = '\0';
        return false;
    }
    
    size_t fileSize = dataFile.size();
    dataFile.close();
    
    if (fileSize == 0) {
        Serial.println("WARNING: Log file created but appears empty");
        Serial.print("  Filename: ");
        Serial.println(filename);
        SD.remove(filename);
        digitalWrite(SD_CS, HIGH);
        filename[0] = '\0';
        return false;
    }
    
    // Give SD card time to complete write operations
    delay(10);

    Serial.print("New file created: ");
    Serial.println(filename);

    digitalWrite(SD_CS, HIGH); // Deselect after operations
    return true;
}

/**
 * Logs data to the SD card
 * @param newEvent the event to log
 * @return true if successful, false if failed
 */
bool FED4::logData(const String &newEvent)
{
    // Check if SD card available flag is set
    if (!sdCardAvailable) {
        Serial.println("WARNING: Cannot log data - SD card not available");
        return false;
    }
    
    // Check if log file was created successfully
    if (filename[0] == '\0') {
        Serial.println("WARNING: Cannot log data - no log file created");
        return false;
    }
    
    // Set new event if provided
    if (newEvent.length() > 0)
    {
        setEvent(newEvent);
    }
    const bool isVital = (event == "Vital");

    File dataFile;
    SPI.setBitOrder(MSBFIRST);

    DateTime now = rtc.now();
    float currentSeconds = round((millis() / 1000.000) * 1000) / 1000.0; // Get current seconds rounded to 3 decimals

    // Open file for writing
    digitalWrite(SD_CS, LOW); // Select SD card for operation

    //SD.open() with a timeout
    unsigned long timeout = millis() + 500;
    do {
        dataFile = SD.open(filename, FILE_APPEND);
        if (!dataFile) delay(10);
    } while (!dataFile && millis() < timeout);

    // If the file is not found, try to reinitialize the SD card - this allows for hot swapping of the SD card
    if (!dataFile)
    {
        Serial.println("Failed to open log file for writing");
        Serial.print("Attempting to reinitialize SD card...");
        
        // Properly restart SPI interface
        SPI.end();
        delay(10); // Allow SPI to fully shut down
        
        // Reset the CS pin to ensure clean state
        pinMode(SD_CS, OUTPUT);
        digitalWrite(SD_CS, HIGH);
        delay(1);
        
        // Restart SPI with proper initialization
        SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI, SD_CS);
        SPI.setBitOrder(MSBFIRST);
        SPI.setDataMode(SPI_MODE0);
        delay(10); // Allow SD card to stabilize
                       
        // Test file system access
        if (!SD.exists("/")) {
            SD.end();
            delay(10);
            
            if (!SD.begin(SD_CS, SPI, 4000000)) { 
                Serial.println("Failed");
                digitalWrite(SD_CS, HIGH);
                reclaimSpiForDisplay();
                return false;
            }
        }
        
        delay(10); // Allow SD card to stabilize
         
        // Check if our specific file exists
        if (!SD.exists(filename)) {
            Serial.println("File not found after reinit");
            digitalWrite(SD_CS, HIGH);
            reclaimSpiForDisplay();
            return false;
        }

        //SD.open() with a timeout
        unsigned long timeout = millis() + 500;
        do {
            dataFile = SD.open(filename, FILE_APPEND);
            if (!dataFile) delay(10);
        } while (!dataFile && millis() < timeout);

        if (!dataFile) {
            Serial.println("Failed to open file even though it exists");
            Serial.print("SD card type: ");
            uint8_t cardType = SD.cardType();
            if (cardType == CARD_NONE) {
                Serial.println("No SD card");
            } else if (cardType == CARD_MMC) {
                Serial.println("MMC");
            } else if (cardType == CARD_SD) {
                Serial.println("SDSC");
            } else if (cardType == CARD_SDHC) {
                Serial.println("SDHC");
            } else {
                Serial.println("UNKNOWN");
            }
            digitalWrite(SD_CS, HIGH);
            noPix();
            reclaimSpiForDisplay();
            return false;
        }
        Serial.println("Success!");
        sdCardAvailable = true;
    }

    // Write timestamp
    dataFile.printf("%04d-%02d-%02d %02d:%02d:%02d,%f,%llX,",
                    now.year(), now.month(), now.day(),
                    now.hour(), now.minute(), now.second(),
                    currentSeconds,
                    ESP.getEfuseMac());

    // Write mouse ID and other info
    char formattedMouseId[8];
    int mouseIdValue = mouseId.toInt();
    if (mouseIdValue <= 0 || mouseIdValue > 9999) {
        // Handle invalid or out-of-range values
        snprintf(formattedMouseId, sizeof(formattedMouseId), "%.4s", mouseId.c_str());
    } else {
        snprintf(formattedMouseId, sizeof(formattedMouseId), "%04d", mouseIdValue);
    }
    
    dataFile.printf("%s,%s,%s,%s,%s,%d,%s,",
                    formattedMouseId,
                    sex.c_str(),
                    strain.c_str(),
                    libraryVer,
                    program.c_str(),
                    FR,
                    event.c_str());

    dataFile.printf("%d,%d,%d,%d,", pelletCount, leftCount, rightCount, centerCount);
    dataFile.printf("%d,%d,", blockPelletCount, blockPokeCount);

    // Motor / retrieval columns on terminal feed outcomes
    if (event == "PelletTaken" || event == "LatePelletTaken" ||
        event == "PelletNotDetected" || event == "DispenseError")
    {
        if (event == "PelletTaken" || event == "LatePelletTaken")
        {
            // Numeric seconds always (late takes may be >> 20 s; no TimedOut string)
            dataFile.printf("%.3f,", retrievalTime);
            dataFile.printf("%.3f,", pokeDuration);
            dataFile.write(dispenseError ? '1' : '0');
        }
        else if (event == "PelletNotDetected")
        {
            dataFile.print("0,");
            dataFile.printf("%.3f,", pokeDuration);
            dataFile.write('1'); // settle miss
        }
        else
        {
            // DispenseError — hard jam give-up only (not during jam-clear moves)
            dataFile.print("0,");
            dataFile.printf("%.3f,", pokeDuration);
            dataFile.write('1');
        }
        dataFile.write(',');
        dataFile.print(int(motorTurns / 25));
        dataFile.write(',');
        motorTurns = 0;
    }
    else if (event == "Left" || event == "Center" || event == "Right")
    {
        // pokeDuration is measured in capturePoke() on every poke — record it
        // here too so hold-time analysis works from the behavioral CSV alone.
        dataFile.print(",");                    // RetrievalTime
        dataFile.printf("%.3f,", pokeDuration); // PokeDuration
        dataFile.print(",,");                   // DispenseError, MotorTurns
    }
    else
    {
        dataFile.print(",,,,"); // RetrievalTime, PokeDuration, DispenseError, MotorTurns
    }

    // Activity is Vital-only, as a 0.00–1.00 fraction of the rolling window.
    // 1.00 is a hold in every sample gap. Blank until one full ~4 s gap has
    // been scored. Event rows leave the cell blank. The counter is still read
    // here so the window stays current.
    if (useMotionSensor && pirCounterAvailable) {
        updateMotionCount();
    }
    if (!isVital) {
        dataFile.print(",");
    } else if (!useMotionSensor) {
        dataFile.print("Disabled,");
    } else if (!pirCounterAvailable) {
        dataFile.print("NoCounter,");
    } else if (!activityReady) {
        dataFile.print(",");
    } else {
        float fraction = activityPercent / 100.0f;
        if (fraction < 0.0f) {
            fraction = 0.0f;
        } else if (fraction > 1.0f) {
            fraction = 1.0f;
        }
        dataFile.printf("%.2f,", fraction);
    }

    // Header is fixed. Optional groups print empty cells when their flag is off.
    // GasResistance is Vital-only (heater current); a failed read stays blank.
    dataFile.printf("%.1f,%.1f,", temperature, humidity);
    if (logGasPressure) {
        dataFile.printf("%.1f,", pressure);
    } else {
        dataFile.print(",");
    }
    if (isVital && logGasPressure && vitalGasResistance > 0.0f) {
        dataFile.printf("%.1f,", vitalGasResistance);
    } else {
        dataFile.print(",");
    }
    dataFile.printf("%.3f,", lux);
    if (logWhite) {
        dataFile.printf("%.3f,", white);
    } else {
        dataFile.print(",");
    }
    if (logHeap) {
        dataFile.printf("%d,%d,%d,",
                        ESP.getFreeHeap(),
                        ESP.getHeapSize(),
                        ESP.getMinFreeHeap());
    } else {
        dataFile.print(",,,");
    }
    dataFile.printf("%d,%.2f,%.2f\n",
                    wakeCount,
                    cellVoltage,
                    cellPercent);

    // Clean up
    dataFile.flush();  // Force write to SD card
    
    // Check if there were any write errors
    if (dataFile.getWriteError()) {
        Serial.println("WARNING: Failed to write data to log file");
        Serial.print("  Filename: ");
        Serial.println(filename);
        Serial.print("  Event: ");
        Serial.println(event);
        dataFile.clearWriteError();
        dataFile.close();
        digitalWrite(SD_CS, HIGH);
        noPix();
        reclaimSpiForDisplay();
        return false;
    }
    
    dataFile.close();
    digitalWrite(SD_CS, HIGH);
    noPix();

    // Do not refresh here — shared SPI was at SD rates; waitUntil/feed callers
    // paint once via update()/updateDisplay(). Reclaim bus for a following MIP write.
    reclaimSpiForDisplay();

    return true;
}

/********************************************************
 * Touch diagnostic log (separate <base>_T.CSV)
 *
 * Instrumentation only — no calibration behaviour changes. Captures both
 * detection models side by side on every wake:
 *   hardware  smooth − benchmark >= wakeAbs   (benchmark auto-tracks drift)
 *   software  smooth − idle      >= riseThresh × idle   (idle frozen at char)
 * so drift can be separated from sensitivity loss offline.
 ********************************************************/

#if FED4_ENABLE_TOUCH_LOG

/**
 * Creates the touch diagnostic log next to the behavioral log, sharing its
 * file number so the pair is unambiguous: /FED4_<id>_<YYYYMMDD>_<NN>_T.CSV
 * Must be called after createLogFile() (derives its name from filename).
 * @return true if the header was written
 */
bool FED4::createTouchLogFile()
{
    touchLogAvailable = false;
    touchFilename[0] = '\0';

    if (!sdCardAvailable || filename[0] == '\0')
    {
        Serial.println("Touch log: no behavioral log file — touch logging disabled");
        return false;
    }

    // <base>.CSV -> <base>_T.CSV (shares createLogFile()'s chosen file number)
    const size_t baseLen = strlen(filename);
    const size_t extLen = 4; // ".CSV"
    if (baseLen <= extLen || baseLen - extLen + 6 >= sizeof(touchFilename))
    {
        Serial.println("Touch log: cannot derive touch filename");
        return false;
    }
    memcpy(touchFilename, filename, baseLen - extLen);
    strcpy(touchFilename + (baseLen - extLen), "_T.CSV");

    SPI.setBitOrder(MSBFIRST);
    digitalWrite(SD_CS, LOW);

    if (SD.exists(touchFilename))
    {
        SD.remove(touchFilename);
        delay(10);
    }

    File touchFile = SD.open(touchFilename, FILE_WRITE);
    if (!touchFile)
    {
        digitalWrite(SD_CS, HIGH);
        Serial.print("WARNING: Failed to create touch log file: ");
        Serial.println(touchFilename);
        touchFilename[0] = '\0';
        reclaimSpiForDisplay();
        return false;
    }

    touchFile.print("DateTime,ElapsedSeconds,DeviceUID,LibraryVer,Program,MouseID,RowType,Mode,WakeSource,");
    touchFile.print("Pad,LatchPad,ConfirmPad,");
    touchFile.print("SmoothL,SmoothC,SmoothR,BenchL,BenchC,BenchR,");
    touchFile.print("IdleL,IdleC,IdleR,StdL,StdC,StdR,");
    touchFile.print("RiseThreshL,RiseThreshC,RiseThreshR,WakeAbsL,WakeAbsC,WakeAbsR,");
    touchFile.print("PeakSmooth,PokeDuration,");
    touchFile.print("RecharCount,ProxMm,Motion,Temperature,Humidity,BatteryVoltage,BatteryPercent,WakeCount,");
    // Build-1 diagnostics (see docs/wiki/Poke-Functionality.md) — appended after
    // WakeCount so older parsers / pd.concat of mixed-vintage files keep working.
    touchFile.print("ScanPeriodUs,MeasUsL,MeasUsC,MeasUsR,TimeoutCount,");
    touchFile.print("StatusMask,IsrChan,IsrMask,IsrCount,");
    touchFile.println("PeakL,PeakC,PeakR,ConfirmAgreed,ReleaseWaitMs");

    touchFile.flush();
    if (touchFile.getWriteError())
    {
        Serial.print("WARNING: Failed to write touch log header: ");
        Serial.println(touchFilename);
        touchFile.close();
        SD.remove(touchFilename);
        digitalWrite(SD_CS, HIGH);
        touchFilename[0] = '\0';
        reclaimSpiForDisplay();
        return false;
    }

    touchFile.close();
    digitalWrite(SD_CS, HIGH);
    delay(10);
    reclaimSpiForDisplay();

    touchLogAvailable = true;
    Serial.print("New touch log created: ");
    Serial.println(touchFilename);

    return true;
}

static const char *fed4TouchPadName(uint8_t padIndex)
{
    switch (padIndex)
    {
    case 1:
        return "Left";
    case 2:
        return "Center";
    case 3:
        return "Right";
    default:
        return "None";
    }
}

static const char *fed4WakeSourceName(FedWakeSource source)
{
    switch (source)
    {
    case FedWakeSource::Touch:
        return "Touch";
    case FedWakeSource::Button:
        return "Button";
    case FedWakeSource::Timer:
        return "Timer";
    case FedWakeSource::Interrupt:
        return "Interrupt";
    default:
        return "None";
    }
}

/**
 * Appends one row to the touch diagnostic log.
 * @param rowType BootChar | Heartbeat | Poke | TouchMiss | Rechar |
 *                Stuck | ReleaseWait
 * @return true if the row was written
 *
 * Environment / battery columns are the cached refreshSensors() snapshot — they
 * are stale on Poke rows because update(FedUpdateMode::Poke) skips the sensor
 * poll. Heartbeat rows carry the previous full update()'s values (≤ one wake
 * interval old). Deliberately not re-polled: the poke path is latency-sensitive.
 * On failure the touch log is disabled and the behavioral log owns SD recovery.
 */
bool FED4::logTouch(const char *rowType)
{
    if (!sdCardAvailable || !touchLogAvailable || touchFilename[0] == '\0')
    {
        return false;
    }

    // prox() blocks up to 100 ms — keep it off the poke path (wiki latency model)
    const bool pollProx = (strcmp(rowType, "Heartbeat") == 0) ||
                          (strcmp(rowType, "Rechar") == 0);
    const int proxMm = pollProx ? prox() : -1;

    const uint32_t smoothL = fed4TouchRead(TOUCH_PAD_LEFT);
    const uint32_t smoothC = fed4TouchRead(TOUCH_PAD_CENTER);
    const uint32_t smoothR = fed4TouchRead(TOUCH_PAD_RIGHT);
    const uint32_t benchL = fed4TouchReadBenchmark(TOUCH_PAD_LEFT);
    const uint32_t benchC = fed4TouchReadBenchmark(TOUCH_PAD_CENTER);
    const uint32_t benchR = fed4TouchReadBenchmark(TOUCH_PAD_RIGHT);

    SPI.setBitOrder(MSBFIRST);

    DateTime now = rtc.now();
    float currentSeconds = round((millis() / 1000.000) * 1000) / 1000.0;

    digitalWrite(SD_CS, LOW);

    File touchFile;
    unsigned long timeout = millis() + 500;
    do {
        touchFile = SD.open(touchFilename, FILE_APPEND);
        if (!touchFile) delay(10);
    } while (!touchFile && millis() < timeout);

    if (!touchFile)
    {
        // No SD reinit here — logData() owns hot-swap recovery. Stop touch
        // logging rather than adding a second recovery path to the wake cycle.
        Serial.print("WARNING: touch log unavailable, disabling: ");
        Serial.println(touchFilename);
        touchLogAvailable = false;
        digitalWrite(SD_CS, HIGH);
        reclaimSpiForDisplay();
        return false;
    }

    char formattedMouseId[8];
    int mouseIdValue = mouseId.toInt();
    if (mouseIdValue <= 0 || mouseIdValue > 9999) {
        snprintf(formattedMouseId, sizeof(formattedMouseId), "%.4s", mouseId.c_str());
    } else {
        snprintf(formattedMouseId, sizeof(formattedMouseId), "%04d", mouseIdValue);
    }

    // Identity
    touchFile.printf("%04d-%02d-%02d %02d:%02d:%02d,%f,%llX,%s,%s,%s,%s,%s,%s,",
                     now.year(), now.month(), now.day(),
                     now.hour(), now.minute(), now.second(),
                     currentSeconds,
                     ESP.getEfuseMac(),
                     libraryVer,
                     program.c_str(),
                     formattedMouseId,
                     rowType,
                     touchLogMode ? touchLogMode : "",
                     fed4WakeSourceName(lastWakeSource));

    // Identification — LatchPad/ConfirmPad/PeakSmooth/PokeDuration/PeakL-C-R/
    // ConfirmAgreed are only meaningful on Poke rows; they are stale carry-over
    // from the last poke otherwise (capturePoke() is the only writer of these
    // globals) and would otherwise invite false conclusions, e.g. a PeakSmooth
    // from hours ago sitting on every quiet Heartbeat row.
    const bool isPokeRow = (strcmp(rowType, "Poke") == 0);
    const int latchPadOut = isPokeRow ? fed4TouchLastLatchPad() : 0;
    const int confirmPadOut = isPokeRow ? fed4TouchLastConfirmPad() : 0;

    touchFile.printf("%s,%d,%d,", fed4TouchPadName(wakePad), latchPadOut,
                     confirmPadOut);

    // Live signal + hardware baseline (the two the HW wake actually compares)
    touchFile.printf("%lu,%lu,%lu,%lu,%lu,%lu,",
                     (unsigned long)smoothL, (unsigned long)smoothC,
                     (unsigned long)smoothR, (unsigned long)benchL,
                     (unsigned long)benchC, (unsigned long)benchR);

    // Software baseline (frozen at characterization)
    touchFile.printf("%lu,%lu,%lu,%.1f,%.1f,%.1f,",
                     (unsigned long)fed4TouchIdleL, (unsigned long)fed4TouchIdleC,
                     (unsigned long)fed4TouchIdleR,
                     (double)fed4TouchStdL, (double)fed4TouchStdC,
                     (double)fed4TouchStdR);

    // Thresholds
    touchFile.printf("%.5f,%.5f,%.5f,%lu,%lu,%lu,",
                     (double)fed4TouchRiseThreshL, (double)fed4TouchRiseThreshC,
                     (double)fed4TouchRiseThreshR,
                     (unsigned long)fed4TouchWakeAbsL,
                     (unsigned long)fed4TouchWakeAbsC,
                     (unsigned long)fed4TouchWakeAbsR);

    // Poke amplitude / hold time (0 / 0.0 on non-Poke rows — see note above)
    touchFile.printf("%lu,%.3f,",
                     isPokeRow ? (unsigned long)fed4TouchLastPeakSmooth() : 0UL,
                     isPokeRow ? pokeDuration : 0.0f);

    // State and covariates (cached sensor snapshot — see note above)
    touchFile.printf("%lu,%d,", (unsigned long)fed4TouchRecharCount(), proxMm);
    if (!useMotionSensor) {
        touchFile.print("Disabled,");
    } else if (!pirCounterAvailable) {
        touchFile.print("NoCounter,");
    } else {
        updateMotionCount();
        if (!activityReady) {
            touchFile.print(",");
        } else {
            touchFile.printf("%.1f,", activityPercent);
        }
    }
    touchFile.printf("%.1f,%.1f,%.2f,%.2f,%d,",
                     temperature, humidity, cellVoltage, cellPercent, wakeCount);

    // Build-1 diagnostics
    touchFile.printf("%lu,%lu,%lu,%lu,%lu,",
                     (unsigned long)fed4TouchScanPeriodUs(),
                     (unsigned long)fed4TouchMeasUs(1),
                     (unsigned long)fed4TouchMeasUs(2),
                     (unsigned long)fed4TouchMeasUs(3),
                     (unsigned long)fed4TouchTimeoutCount());
    touchFile.printf("%lu,%d,%lu,%lu,",
                     (unsigned long)fed4TouchLiveStatusMask(),
                     fed4TouchLastIsrChan(), (unsigned long)fed4TouchLastIsrMask(),
                     (unsigned long)fed4TouchIsrCount());
    touchFile.printf("%lu,%lu,%lu,%d,%.3f\n",
                     isPokeRow ? (unsigned long)fed4TouchLastPeakL() : 0UL,
                     isPokeRow ? (unsigned long)fed4TouchLastPeakC() : 0UL,
                     isPokeRow ? (unsigned long)fed4TouchLastPeakR() : 0UL,
                     isPokeRow ? (fed4TouchLastConfirmAgreed() ? 1 : 0) : 0,
                     touchLastReleaseWaitMs);

    touchFile.flush();

    if (touchFile.getWriteError())
    {
        Serial.print("WARNING: Failed to write touch log row: ");
        Serial.println(rowType);
        touchFile.clearWriteError();
        touchFile.close();
        touchLogAvailable = false;
        digitalWrite(SD_CS, HIGH);
        reclaimSpiForDisplay();
        return false;
    }

    touchFile.close();
    digitalWrite(SD_CS, HIGH);
    reclaimSpiForDisplay();
    return true;
}

#else // !FED4_ENABLE_TOUCH_LOG

bool FED4::createTouchLogFile() { return false; }
bool FED4::logTouch(const char *rowType) { (void)rowType; return false; }

#endif // FED4_ENABLE_TOUCH_LOG

#if FED4_PELLET_TEST

static const char *fed4DriveModeName(FedDriveMode mode)
{
    switch (mode)
    {
    case FedDriveMode::Wave1Coil:
        return "Wave1Coil";
    case FedDriveMode::Half:
        return "Half";
    default:
        return "Full2Coil";
    }
}

static const char *fed4DispenseDirName(FedDispenseDir dir)
{
    switch (dir)
    {
    case FedDispenseDir::CCW:
        return "CCW";
    case FedDispenseDir::AlternatePerPellet:
        return "Alternate";
    case FedDispenseDir::Rock:
        return "Rock";
    default:
        return "CW";
    }
}

static void fed4JamModeName(const FedDispenseConfig &cfg, char *out, size_t n)
{
    if (!cfg.minorJam && !cfg.vibrateJam && !cfg.reverseOnStall)
    {
        snprintf(out, n, "none");
        return;
    }
    snprintf(out, n, "%s%s%s",
             cfg.minorJam ? "minor" : "",
             cfg.vibrateJam ? (cfg.minorJam ? "+vibrate" : "vibrate") : "",
             cfg.reverseOnStall ? ((cfg.minorJam || cfg.vibrateJam) ? "+reverse" : "reverse") : "");
}

bool FED4::createPelletLogFile()
{
    pelletLogAvailable = false;
    pelletFilename[0] = '\0';

    if (!sdCardAvailable || filename[0] == '\0')
    {
        Serial.println("Pellet log: no behavioral log file — pellet logging disabled");
        return false;
    }

    const size_t baseLen = strlen(filename);
    const size_t extLen = 4; // ".CSV"
    if (baseLen <= extLen || baseLen - extLen + 6 >= sizeof(pelletFilename))
    {
        Serial.println("Pellet log: cannot derive pellet filename");
        return false;
    }
    memcpy(pelletFilename, filename, baseLen - extLen);
    strcpy(pelletFilename + (baseLen - extLen), "_P.CSV");

    SPI.setBitOrder(MSBFIRST);
    digitalWrite(SD_CS, LOW);

    if (SD.exists(pelletFilename))
    {
        SD.remove(pelletFilename);
        delay(10);
    }

    File pelletFile = SD.open(pelletFilename, FILE_WRITE);
    if (!pelletFile)
    {
        digitalWrite(SD_CS, HIGH);
        Serial.print("WARNING: Failed to create pellet log file: ");
        Serial.println(pelletFilename);
        pelletFilename[0] = '\0';
        reclaimSpiForDisplay();
        return false;
    }

    pelletFile.print("DateTime,ElapsedSeconds,RunId,Preset,HopperHoles,DriveMode,StepUs,Direction,");
    pelletFile.print("PauseEvery,PauseMs,ChunkGapMs,StepsPerChunk,RockFwd,RockBack,StallSteps,ReverseSteps,JamMode,RowType,");
    pelletFile.print("PelletIdx,IsrTotal,DropsThisCycle,StepsToPellet,MotorOnMs,CycleMs,Reversals,MinorJams,Vibrates,HardFails,Aborted,");
    pelletFile.println("Temperature,Humidity,Pressure,GasResistance,Lux,White,BatteryVoltage,BatteryPercent");

    pelletFile.flush();
    if (pelletFile.getWriteError())
    {
        Serial.print("WARNING: Failed to write pellet log header: ");
        Serial.println(pelletFilename);
        pelletFile.close();
        SD.remove(pelletFilename);
        digitalWrite(SD_CS, HIGH);
        pelletFilename[0] = '\0';
        reclaimSpiForDisplay();
        return false;
    }

    pelletFile.close();
    digitalWrite(SD_CS, HIGH);
    delay(10);
    reclaimSpiForDisplay();

    pelletLogAvailable = true;
    Serial.print("New pellet log created: ");
    Serial.println(pelletFilename);
    return true;
}

bool FED4::logPelletRow(const char *rowType, const char *preset, uint16_t runId,
                        const FedPelletResult &result)
{
    if (!sdCardAvailable || !pelletLogAvailable || pelletFilename[0] == '\0')
    {
        return false;
    }

    char jam[32];
    fed4JamModeName(dispenseCfg, jam, sizeof(jam));

    SPI.setBitOrder(MSBFIRST);
    DateTime now = rtc.now();
    const float currentSeconds = round((millis() / 1000.000f) * 1000) / 1000.0f;

    digitalWrite(SD_CS, LOW);

    File pelletFile;
    const unsigned long timeout = millis() + 500;
    do
    {
        pelletFile = SD.open(pelletFilename, FILE_APPEND);
        if (!pelletFile)
        {
            delay(10);
        }
    } while (!pelletFile && millis() < timeout);

    if (!pelletFile)
    {
        Serial.print("WARNING: pellet log unavailable, disabling: ");
        Serial.println(pelletFilename);
        pelletLogAvailable = false;
        digitalWrite(SD_CS, HIGH);
        reclaimSpiForDisplay();
        return false;
    }

    pelletFile.printf("%04d-%02d-%02d %02d:%02d:%02d,%.3f,%u,%s,%u,%s,%lu,%s,",
                      now.year(), now.month(), now.day(),
                      now.hour(), now.minute(), now.second(),
                      currentSeconds,
                      (unsigned)runId,
                      preset ? preset : "",
                      (unsigned)dispenseCfg.hopperHoles,
                      fed4DriveModeName(dispenseCfg.driveMode),
                      (unsigned long)dispenseCfg.stepUs,
                      fed4DispenseDirName(dispenseCfg.direction));

    pelletFile.printf("%u,%lu,%u,%u,%u,%u,%u,%u,%s,%s,",
                      (unsigned)dispenseCfg.pauseEveryTurns,
                      (unsigned long)dispenseCfg.pauseMs,
                      (unsigned)dispenseCfg.chunkGapMs,
                      (unsigned)dispenseCfg.stepsPerChunk,
                      (unsigned)dispenseCfg.rockForward,
                      (unsigned)dispenseCfg.rockBack,
                      (unsigned)dispenseCfg.stallSteps,
                      (unsigned)dispenseCfg.reverseSteps,
                      jam,
                      rowType ? rowType : "");

    pelletFile.printf("%u,%lu,%u,%lu,%lu,%lu,%u,%u,%u,%u,%u,",
                      (unsigned)result.pelletIdx,
                      (unsigned long)result.isrTotal,
                      (unsigned)result.dropsThisCycle,
                      (unsigned long)result.stepsToPellet,
                      (unsigned long)result.motorOnMs,
                      (unsigned long)result.cycleMs,
                      (unsigned)result.reversals,
                      (unsigned)result.minorJams,
                      (unsigned)result.vibrates,
                      (unsigned)result.hardFails,
                      (unsigned)result.aborted);

    pelletFile.printf("%.1f,%.1f,%.1f,%.1f,%.3f,%.3f,%.2f,%.2f\n",
                      temperature, humidity, pressure, gasResistance, lux, white,
                      cellVoltage, cellPercent);

    pelletFile.flush();
    if (pelletFile.getWriteError())
    {
        Serial.print("WARNING: Failed to write pellet log row: ");
        Serial.println(rowType ? rowType : "");
        pelletFile.clearWriteError();
        pelletFile.close();
        pelletLogAvailable = false;
        digitalWrite(SD_CS, HIGH);
        reclaimSpiForDisplay();
        return false;
    }

    pelletFile.close();
    digitalWrite(SD_CS, HIGH);
    reclaimSpiForDisplay();
    return true;
}

#endif // FED4_PELLET_TEST

/**
 * Retrieves a value from the meta.json configuration file
 *
 * Example usage:
 *   String program = getMetaValue("fed", "program");     // returns "Classic"
 *   String mouseId = getMetaValue("subject", "id");      // returns "mouse001"
 */
String FED4::getMetaValue(const char *rootKey, const char *subKey)
{
    // Check if SD card is available first
    if (!sdCardAvailable) {
        return "";
    }
    
    SPI.setBitOrder(MSBFIRST);
    digitalWrite(SD_CS, LOW); // Select SD card for operation

    File metaFile = SD.open(META_FILE, FILE_READ);
    if (!metaFile)
    {
        digitalWrite(SD_CS, HIGH); // Deselect on error
        // SPI.endTransaction();
        Serial.println("Failed to open meta.json");
        return "";
    }

    const size_t capacity = JSON_OBJECT_SIZE(3) + 120; // Increased for nested objects
    DynamicJsonDocument doc(capacity);

    DeserializationError error = deserializeJson(doc, metaFile);
    metaFile.close();

    digitalWrite(SD_CS, HIGH); // Deselect after operations

    if (error)
    {
        Serial.print("deserializeJson() failed: ");
        Serial.println(error.c_str());
        doc.clear(); // Explicitly clear the document
        return "";
    }

    // Get the root object first
    JsonObject rootObj = doc[rootKey];
    if (!rootObj.isNull())
    {
        // Then get the nested value
        const char *value = rootObj[subKey];
        if (value)
        {
            // Create String only once and return it
            String result(value);
            doc.clear(); // Explicitly clear the document
            return result;
        }
    }

    Serial.printf(" - Value not found for %s > %s\n", rootKey, subKey);
    doc.clear(); // Explicitly clear the document
    return "";
}

/**
 * Sets a value in the meta.json configuration file
 *
 * Example usage:
 *   setMetaValue("subject", "id", "mouse001");     // sets {"subject": {"id": "mouse001"}}
 *   setMetaValue("fed", "program", "Classic");     // sets {"fed": {"program": "Classic"}}
 *
 * @param rootKey The top-level key in the JSON object
 * @param subKey The nested key under rootKey
 * @param value The string value to set
 * @return true if successful, false if failed
 */
bool FED4::setMetaValue(const char *rootKey, const char *subKey, const char *value)
{
    // Check if SD card is available first
    if (!sdCardAvailable) {
        return false;
    }
    
    SPI.setBitOrder(MSBFIRST);
    digitalWrite(SD_CS, LOW); // Select SD card for operation

    // First read existing content
    File metaFile = SD.open(META_FILE, FILE_READ);
    const size_t capacity = JSON_OBJECT_SIZE(3) + 120; // Increased for nested objects
    DynamicJsonDocument doc(capacity);

    if (metaFile)
    {
        DeserializationError error = deserializeJson(doc, metaFile);
        metaFile.close();
        if (error)
        {
            Serial.print("deserializeJson() failed: ");
            Serial.println(error.c_str());
            digitalWrite(SD_CS, HIGH);
            doc.clear(); // Explicitly clear the document
            return false;
        }
    }

    // Get or create the root object while preserving existing content
    JsonObject rootObj;
    if (doc.containsKey(rootKey))
    {
        rootObj = doc[rootKey];
    }
    else
    {
        rootObj = doc.createNestedObject(rootKey);
    }

    // Update only the specified subkey
    rootObj[subKey] = value;

    // Open file for writing
    metaFile = SD.open(META_FILE, FILE_WRITE);
    if (!metaFile)
    {
        digitalWrite(SD_CS, HIGH);
        Serial.println("Failed to open meta.json for writing");
        doc.clear(); // Explicitly clear the document
        return false;
    }

    // Write the updated JSON
    if (serializeJson(doc, metaFile) == 0)
    {
        metaFile.close();
        digitalWrite(SD_CS, HIGH);
        Serial.println("Failed to write to meta.json");
        doc.clear(); // Explicitly clear the document
        return false;
    }

    metaFile.close();
    digitalWrite(SD_CS, HIGH); // Deselect after operations
    doc.clear(); // Explicitly clear the document
    return true;
}

void FED4::setProgram(String program)
{
    setMetaValue("fed", "program", program.c_str());
}

void FED4::setSequenceDisplay(const String& sequence, int index, int level)
{
    currentSequence = sequence;
    currentSequenceIndex = index;
    currentSequenceLevel = level;
}

void FED4::setMouseId(String mouseId)
{
    setMetaValue("subject", "id", mouseId.c_str());
}

void FED4::setSex(String sex)
{
    setMetaValue("subject", "sex", sex.c_str());
}

void FED4::setStrain(String strain)
{
    setMetaValue("subject", "strain", strain.c_str());
}

void FED4::setAge(String age)
{
    setMetaValue("subject", "age", age.c_str());
}

/**
 * SD init / log-file failure: alert UI on Kyocera MIP (logical 176×320 portrait),
 * blink strip red, wait for BUTTON_1 (bottom) to continue without logging.
 */
void FED4::handleSDCardError()
{
    Serial.println("SD Card Error - Data won't be saved. Continue?");

    playTone(1000, 8, 0.5);
    delay(100);
    playTone(1000, 8, 0.5);
    delay(100);

    bool ledsOn = true;
    unsigned long lastBlinkTime = 0;
    const unsigned long blinkInterval = 500;

    clearDisplay();
    const int16_t w = width();
    const int16_t h = height();
    fillRect(0, 0, w, h, DISPLAY_BLACK);

    setFont(nullptr);
    setTextSize(2);
    setTextColor(DISPLAY_WHITE);
    setCursor(8, 36);
    print("SD card");
    setCursor(8, 60);
    print("error");

    setTextSize(1);
    setCursor(8, 100);
    print("Data will not");
    setCursor(8, 116);
    print("be saved.");
    setCursor(8, 148);
    print("Check that a");
    setCursor(8, 164);
    print("card is seated.");
    setCursor(8, 220);
    print("Bottom button:");
    setCursor(8, 236);
    print("Continue");
    refresh();

    while (digitalRead(BUTTON_1) == LOW)
    {
        const unsigned long currentTime = millis();
        if (currentTime - lastBlinkTime >= blinkInterval)
        {
            if (ledsOn)
            {
                colorWipe("red", 0);
            }
            else
            {
                lightsOff();
            }
            ledsOn = !ledsOn;
            lastBlinkTime = currentTime;
        }
        delay(10);
    }
    while (digitalRead(BUTTON_1) == HIGH)
    {
        delay(10);
    }

    lowBeep();
    lightsOff();

    clearDisplay();
    fillRect(0, 0, w, h, DISPLAY_BLACK);
    setFont(nullptr);
    setTextSize(1);
    setTextColor(DISPLAY_WHITE);
    setCursor(8, 150);
    print("Continuing...");
    refresh();
    delay(800);

    Serial.println("User chose to continue without SD card");
}