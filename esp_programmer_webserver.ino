
#include "credentials.h"
#include <FS.h>
#include <ESP8266WiFi.h>
#include <ESPAsyncTCP.h>       // https://github.com/me-no-dev/ESPAsyncTCP
#include <ESPAsyncWebServer.h> // https://github.com/me-no-dev/ESPAsyncWebServer

#include <Arduino.h>
#include <LiquidCrystalIO.h> // LiquidCrystalIO indirilecek IoAbstractionWire ile birlikte gelir https://docs.arduino.cc/libraries/liquidcrystalio/

// When using the I2C version, these two extra includes are always needed. Doing this reduces the memory slightly for
// users that are not using I2C.
#include <IoAbstractionWire.h>
#include <Wire.h>

// For most standard I2C backpacks one of the two helper functions below will create you a liquid crystal instance
// that's ready configured for I2C. Important Note: this method assumes a PCF8574 running at 100Khz. If otherwise
// use a custom configuration as you see in many other examples.

// yükleme için bilgisayar açıldıktan sonra uninstal ve install yapılması gerekebiliyor!! (CH34x_Install_Windows_v3_4.EXE) yazılımı ile

// If your backpack is wired RS,RW,EN then use this version
LiquidCrystalI2C_RS_EN(lcd, 0x27, false)
//LiquidCrystalI2C_EN_RS(lcd, 0x27, false)
#define FS SPIFFS

AsyncWebServer server(80);

#define MAX_FILES  250

//################  VERSION  ###########################################
String Version = "1.2";
//################ VARIABLES ###########################################

typedef struct
{
    String filename;
    String ftype;
    String fsize;
    String crc32;
} fileinfo;

typedef union
{
    uint8_t Value;
    struct
    {
        unsigned Burn: 1;
        unsigned Check: 1;
        unsigned Vddon: 1;
        unsigned Beepon: 1;
        unsigned holtek: 1;
        unsigned VddTurnOff: 1;
        unsigned reserved1: 1;
        unsigned reserved2: 1;
    };
} Parameters_t;

String webpage, MessageLine, StreamFilename;
fileinfo Filenames[MAX_FILES];
bool StartupErrors = false;
int start, downloadtime = 1, uploadtime = 1, downloadsize, uploadsize, uploadrate, numfiles;
const unsigned long connectTimeout = 7000; // 7 saniye timeout
const unsigned long reconnectInterval = 30000; // Bağlantı kontrol aralığı (30 saniye)
const int maxAttempts = 3; // Maksimum deneme sayısı
const unsigned long backoffDelay = 1000; // Başarısız denemeler arası gecikme
enum WiFiStates { WF_IDLE, WF_CONNECTING, WF_CONNECTED, WF_FAILED };
WiFiStates wifiState = WF_IDLE;
unsigned long lastStateChange = 0;
int connectAttempts = 0;
Parameters_t parameters;

void setup()
{
    Serial.begin(115200);
    while(!Serial);
    //Serial.println(__FILE__);
    Wire.begin(0, 2);     // UNO+WiFi//see for pins https://en.wikipedia.org/wiki/NodeMCU
    //Wire.begin(12, 14); //NodeMCU kit//see for pins https://en.wikipedia.org/wiki/NodeMCU
    lcd.begin(16, 2);
    lcd.configureBacklightPin(3);
    lcd.backlight();
    lcd.print("Version: 2.0");
    Serial.println("Restart");
    Serial.println("Version: 2.0");

    delay(500);

    WiFi.mode(WIFI_STA);
    startWiFiConnection();

    //Serial.println("Start Format."); // yeni bir chip takılırsaönce bu 3 satır açılıp kod atılacak format tamamlanınca satırlar kapatılıp tekrar kod atılacak!!
    //SPIFFS.format(); //16mbyte(128mbit) için format yaklaşık 110sn sürüyor
    //Serial.println("End Format.");

    if(!SPIFFS.begin())
    {
        Serial.println("Error: Unable to initialize SPIFFS!");
        return;
    }

    //Serial.println("SPIFFS Ready.");

    // ##################### HOMEPAGE HANDLER ###########################
    server.on("/", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        //Serial.println("Home Page...");
#ifdef AccessControl
        if(!request->authenticate(http_username, http_password))
            return request->requestAuthentication();
#endif
        Home();
        request->send(200, "text/html", webpage);
    });

    // ##################### LOGOUT HANDLER ############################
    server.on("/logout", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        LogOut();
        request->send(200, "text/html", webpage);
    });

    // ##################### DOWNLOAD HANDLER ##########################
    server.on("/download", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        //Serial.println("Downloading file...");
        Select_File_For_Function("[DOWNLOAD]", "downloadhandler");
        request->send(200, "text/html", webpage);
    });

    // ##################### UPLOAD HANDLERS ###########################
    server.on("/upload", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        //Serial.println("Uploading file...");
        UploadFileSelect();
        request->send(200, "text/html", webpage);
    });

    server.on("/handleupload", HTTP_POST, [](AsyncWebServerRequest * request) {},
    [](AsyncWebServerRequest * request, const String & filename, size_t index, uint8_t *data,
       size_t len, bool final)
    {
        handleFileUpload(request, filename, index, data, len, final);
    });

    server.on("/handleformat", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Serial.println("Processing Format Request of File System...");
        if(request->getParam("format")->value() == "YES")
        {
            Serial.print("Starting to Format Filing System... ");
            FS.end();
            bool formatted = FS.format();
            if(formatted)
            {
                Serial.println(" Successful Filing System Format... It will take about 2 minutes. Do not cut off the power.");
            }
            else
            {
                Serial.println(" Formatting Failed...");
            }
        }
        all_crc_clear();
        request->redirect("/dir");
    });

    // ##################### STREAM HANDLER ############################
    server.on("/stream", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        //Serial.println("Streaming file...");
        Select_File_For_Function("[STREAM]", "streamhandler");
        request->send(200, "text/html", webpage);
    });

    // ##################### RENAME HANDLER ############################
    server.on("/rename", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        //Serial.println("Renaming file...");
        File_Rename();
        request->send(200, "text/html", webpage);
    });

    // ##################### DIR HANDLER ###############################
    server.on("/dir", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        //Serial.println("File Directory...");
        Dir_func();
        request->send(200, "text/html", webpage);
    });

    // ##################### DELETE HANDLER ############################
    server.on("/delete", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        //Serial.println("Deleting file...");
        Select_File_For_Function("[DELETE]", "deletehandler");
        request->send(200, "text/html", webpage);
    });

    // ##################### FORMAT HANDLER ############################
    server.on("/format", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Serial.println("Request to Format File System...");
        Format();
        request->send(200, "text/html", webpage);
    });

    // ##################### SYSTEM HANDLER ############################
    server.on("/system", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Display_System_Info();
        request->send(200, "text/html", webpage);
    });

    // ##################### IMAGE HANDLER ############################
    server.on("/icon", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        request->send(FS, "/icon.gif", "image/gif");
    });

    // ##################### NOT FOUND HANDLER #########################
    server.onNotFound(notFound);

    server.begin();
    if(!StartupErrors)
        //Serial.println("System started successfully...");
        //else
        //Serial.println("There were problems starting all services...");
        Directory();

    lcd.setCursor(0, 0);
    lcd.print("Ready.      ");
}

void loop()
{
    handleWiFi();
    if(StreamFilename != "")
    {
        lcd.setCursor(0, 0);
        lcd.print("                ");
        lcd.setCursor(0, 0);
        if(StreamFilename.startsWith("/"))
        {
            lcd.print(StreamFilename.substring(1));
        }
        else
        {
            lcd.print(StreamFilename);
        }
        streamFileToSerial(StreamFilename);
        StreamFilename = "";
        Serial.flush();
    }
    else if(Serial.available())
    {
        String filename = Serial.readStringUntil('\n');
        filename.trim();
        if(filename.length() > 0)
        {
            if(filename.equalsIgnoreCase("SUCCES"))
            {
                lcd.setCursor(0, 0);
                lcd.print("                ");
                lcd.setCursor(0, 0);
                lcd.print("OK...");
            }
            else if(filename.equalsIgnoreCase("ERROR"))
            {
                lcd.setCursor(0, 0);
                lcd.print("                ");
                lcd.setCursor(0, 0);
                lcd.print("ERROR !!!");
            }
            else if(checkChecksum(filename))
            {
                //Serial.println("Received filename: " + filename);
                StreamFilename = filename.substring(0, filename.length() - 2);
                Serial.flush();
            }
        }
    }
}

//#############################################################################################

bool checkChecksum(String msg)
{
    String checksumStr = msg.substring(msg.length() - 2);
    uint8_t receivedChecksum = strtol(checksumStr.c_str(), NULL, 16);
    String dataToCheck = msg.substring(0, msg.length() - 2);
    uint8_t calculatedChecksum = 0;
    for(unsigned int i = 0; i < dataToCheck.length(); i++)
    {
        calculatedChecksum ^= (uint8_t)dataToCheck[i];
    }
    calculatedChecksum = calculatedChecksum % 256;

    if(calculatedChecksum == receivedChecksum)
    {
        return true;
    }
    return false;
}

//#############################################################################################

void startWiFiConnection()
{
    WiFi.begin(ssid, password);
    wifiState = WF_CONNECTING;
    lastStateChange = millis();
    connectAttempts++;
    lcd.setCursor(0, 1);
    lcd.printf("Conn: [ %d/%d ]   ", maxAttempts, connectAttempts);
    //Serial.print("WiFi'ye bağlanılıyor (Deneme: ");
    //Serial.print(connectAttempts);
    //Serial.println(")");
}

//#############################################################################################

void handleWiFi()
{
    switch(wifiState)
    {
        case WF_IDLE:
            if(millis() - lastStateChange >= reconnectInterval)
            {
                if(WiFi.status() != WL_CONNECTED)
                {
                    //Serial.println("WiFi bağlantısı kesildi, yeniden bağlanılıyor...");
                    startWiFiConnection();
                }
                else
                {
                    lastStateChange = millis();
                }
            }
            break;

        case WF_CONNECTING:
            if(WiFi.status() == WL_CONNECTED)
            {
                wifiState = WF_CONNECTED;
                connectAttempts = 0; // Deneme sayısını sıfırla
                lcd.setCursor(0, 1);
                lcd.print("                ");
                lcd.setCursor(0, 1);
                lcd.print(WiFi.localIP().toString());
                //Serial.printf("IP Address: %s\n", WiFi.localIP().toString().c_str());
            }
            else if(millis() - lastStateChange >= connectTimeout)
            {
                //Serial.println("Bağlantı başarısız!");
                WiFi.disconnect(false);
                if(connectAttempts >= maxAttempts)
                {
                    wifiState = WF_FAILED;
                    lcd.setCursor(0, 1);
                    lcd.printf("Wait for %ds    ", reconnectInterval / 1000);
                    lastStateChange = millis();
                    //Serial.println("Maksimum deneme sayısına ulaşıldı, bekleniyor...");
                }
                else
                {
                    wifiState = WF_IDLE;
                    lastStateChange = millis();
                    //Serial.printf("Tekrar denemeden önce %lu ms bekleniyor...\n", backoffDelay);
                }
            }
            break;

        case WF_CONNECTED:
            if(WiFi.status() != WL_CONNECTED)
            {
                //Serial.println("WiFi bağlantısı kesildi!");
                wifiState = WF_IDLE;
                lastStateChange = millis();
            }
            break;

        case WF_FAILED:
            if(millis() - lastStateChange >= backoffDelay)
            {
                wifiState = WF_IDLE;
                connectAttempts = 0;
                //Serial.println("Yeniden bağlantı denemesi başlatılıyor...");
            }
            break;
    }
}

//#############################################################################################

void streamFileToSerial(String filename)
{
    filename = convertExtensionToLowerCase(filename);

    unsigned long file_crc = calculateCRC32(filename);

    if(!filename.startsWith("/")) filename = "/" + filename;

    File file = FS.open(filename, "r");

    if(!file)
    {
        //Serial.println("Error: File " + filename + " not found!");
        delay(500);
        lcd.setCursor(0, 0);
        lcd.print("                ");
        lcd.setCursor(0, 0);
        lcd.print("File Not Found!");
        return;
    }

    int file_size = file.size();

    uint8_t buffer[96];

    buffer[0] = 'B';
    buffer[1] = 'O';
    buffer[2] = 'O';
    buffer[3] = 'T';
    buffer[4] = (file_crc & 0xFF);
    buffer[5] = ((file_crc >> 8) & 0xFF);
    buffer[6] = ((file_crc >> 16) & 0xFF);
    buffer[7] = ((file_crc >> 24) & 0xFF);
    buffer[8] = (file_size & 0xFF);
    buffer[9] = ((file_size >> 8) & 0xFF);
    buffer[10] = ((file_size >> 16) & 0xFF);
    buffer[11] = ((file_size >> 24) & 0xFF);
    parameters.Burn = true;
    parameters.Check = true;
    parameters.Beepon = true;
    parameters.Vddon = true;
    if(filename.endsWith(".mtp"))
    {
        parameters.holtek = true;
    }
    else
    {
        parameters.holtek = false;
    }
    parameters.VddTurnOff = true;
    buffer[12] = parameters.Value;
    Serial.write(buffer, 13);

    delay(500);

    while(file.available())
    {
        size_t bytesRead = file.readBytes((char *)buffer, sizeof(buffer));
        Serial.write(buffer, bytesRead);
    }
    file.close();
}

//#############################################################################################

String convertExtensionToLowerCase(String fileName)
{

    int dotIndex = fileName.lastIndexOf('.');

    if(dotIndex == -1 || dotIndex == fileName.length() - 1)
    {
        return fileName;
    }

    String namePart = fileName.substring(0, dotIndex);
    String extension = fileName.substring(dotIndex + 1);

    extension.toLowerCase();
    return namePart + "." + extension;
}

//#############################################################################################

// CRC-32 tablosu (önceden hesaplanmış)
static const uint32_t crc32_table[256] =
{
    0x00000000, 0x77073096, 0xee0e612c, 0x990951ba, 0x076dc419, 0x706af48f,
    0xe963a535, 0x9e6495a3, 0x0edb8832, 0x79dcb8a4, 0xe0d5e91e, 0x97d2d988,
    0x09b64c2b, 0x7eb17cbd, 0xe7b82d07, 0x90bf1d91, 0x1db71064, 0x6ab020f2,
    0xf3b97148, 0x84be41de, 0x1adad47d, 0x6ddde4eb, 0xf4d4b551, 0x83d385c7,
    0x136c9856, 0x646ba8c0, 0xfd62f97a, 0x8a65c9ec, 0x14015c4f, 0x63066cd9,
    0xfa0f3d63, 0x8d080df5, 0x3b6e20c8, 0x4c69105e, 0xd56041e4, 0xa2677172,
    0x3c03e4d1, 0x4b04d447, 0xd20d85fd, 0xa50ab56b, 0x35b5a8fa, 0x42b2986c,
    0xdbbbc9d6, 0xacbcf940, 0x32d86ce3, 0x45df5c75, 0xdcd60dcf, 0xabd13d59,
    0x26d930ac, 0x51de003a, 0xc8d75180, 0xbfd06116, 0x21b4f4b5, 0x56b3c423,
    0xcfba9599, 0xb8bda50f, 0x2802b89e, 0x5f058808, 0xc60cd9b2, 0xb10be924,
    0x2f6f7c87, 0x58684c11, 0xc1611dab, 0xb6662d3d, 0x76dc4190, 0x01db7106,
    0x98d220bc, 0xefd5102a, 0x71b18589, 0x06b6b51f, 0x9fbfe4a5, 0xe8b8d433,
    0x7807c9a2, 0x0f00f934, 0x9609a88e, 0xe10e9818, 0x7f6a0dbb, 0x086d3d2d,
    0x91646c97, 0xe6635c01, 0x6b6b51f4, 0x1c6c6162, 0x856530d8, 0xf262004e,
    0x6c0695ed, 0x1b01a57b, 0x8208f4c1, 0xf50fc457, 0x65b0d9c6, 0x12b7e950,
    0x8bbeb8ea, 0xfcb9887c, 0x62dd1ddf, 0x15da2d49, 0x8cd37cf3, 0xfbd44c65,
    0x4db26158, 0x3ab551ce, 0xa3bc0074, 0xd4bb30e2, 0x4adfa541, 0x3dd895d7,
    0xa4d1c46d, 0xd3d6f4fb, 0x4369e96a, 0x346ed9fc, 0xad678846, 0xda60b8d0,
    0x44042d73, 0x33031de5, 0xaa0a4c5f, 0xdd0d7cc9, 0x5005713c, 0x270241aa,
    0xbe0b1010, 0xc90c2086, 0x5768b525, 0x206f85b3, 0xb966d409, 0xce61e49f,
    0x5edef90e, 0x29d9c998, 0xb0d09822, 0xc7d7a8b4, 0x59b33d17, 0x2eb40d81,
    0xb7bd5c3b, 0xc0ba6cad, 0xedb88320, 0x9abfb3b6, 0x03b6e20c, 0x74b1d29a,
    0xead54739, 0x9dd277af, 0x04db2615, 0x73dc1683, 0xe3630b12, 0x94643b84,
    0x0d6d6a3e, 0x7a6a5aa8, 0xe40ecf0b, 0x9309ff9d, 0x0a00ae27, 0x7d079eb1,
    0xf00f9344, 0x8708a3d2, 0x1e01f268, 0x6906c2fe, 0xf762575d, 0x806567cb,
    0x196c3671, 0x6e6b06e7, 0xfed41b76, 0x89d32be0, 0x10da7a5a, 0x67dd4acc,
    0xf9b9df6f, 0x8ebeeff9, 0x17b7be43, 0x60b08ed5, 0xd6d6a3e8, 0xa1d1937e,
    0x38d8c2c4, 0x4fdff252, 0xd1bb67f1, 0xa6bc5767, 0x3fb506dd, 0x48b2364b,
    0xd80d2bda, 0xaf0a1b4c, 0x36034af6, 0x41047a60, 0xdf60efc3, 0xa867df55,
    0x316e8eef, 0x4669be79, 0xcb61b38c, 0xbc66831a, 0x256fd2a0, 0x5268e236,
    0xcc0c7795, 0xbb0b4703, 0x220216b9, 0x5505262f, 0xc5ba3bbe, 0xb2bd0b28,
    0x2bb45a92, 0x5cb36a04, 0xc2d7ffa7, 0xb5d0cf31, 0x2cd99e8b, 0x5bdeae1d,
    0x9b64c2b0, 0xec63f226, 0x756aa39c, 0x026d930a, 0x9c0906a9, 0xeb0e363f,
    0x72076785, 0x05005713, 0x95bf4a82, 0xe2b87a14, 0x7bb12bae, 0x0cb61b38,
    0x92d28e9b, 0xe5d5be0d, 0x7cdcefb7, 0x0bdbdf21, 0x86d3d2d4, 0xf1d4e242,
    0x68ddb3f8, 0x1fda836e, 0x81be16cd, 0xf6b9265b, 0x6fb077e1, 0x18b74777,
    0x88085ae6, 0xff0f6a70, 0x66063bca, 0x11010b5c, 0x8f659eff, 0xf862ae69,
    0x616bffd3, 0x166ccf45, 0xa00ae278, 0xd70dd2ee, 0x4e048354, 0x3903b3c2,
    0xa7672661, 0xd06016f7, 0x4969474d, 0x3e6e77db, 0xaed16a4a, 0xd9d65adc,
    0x40df0b66, 0x37d83bf0, 0xa9bcae53, 0xdebb9ec5, 0x47b2cf7f, 0x30b5ffe9,
    0xbdbdf21c, 0xcabac28a, 0x53b39330, 0x24b4a3a6, 0xbad03605, 0xcdd70693,
    0x54de5729, 0x23d967bf, 0xb3667a2e, 0xc4614ab8, 0x5d681b02, 0x2a6f2b94,
    0xb40bbe37, 0xc30c8ea1, 0x5a05df1b, 0x2d02ef8d
};

unsigned long calculateCRC32(const String &filename)
{
    File file;
    if(!filename.startsWith("/"))
    {
        file = SPIFFS.open("/" + filename, "r");
    }
    else
    {
        file = SPIFFS.open(filename, "r");
    }
    if(!file)
    {
        return 0;
    }

    unsigned long crc = 0xFFFFFFFFL;
    uint8_t buffer[512]; // Tampon boyutunu artırdık (512 bayt)
    size_t bytesRead;

    while(file.available())
    {
        bytesRead = file.readBytes((char *)buffer, sizeof(buffer));
        for(size_t i = 0; i < bytesRead; i++)
        {
            crc = (crc >> 8) ^ crc32_table[(crc ^ buffer[i]) & 0xFF];
        }
    }
    file.close();
    return crc ^ 0xFFFFFFFFL;
}

//#############################################################################################

void all_crc_clear()
{
    int index = 0;
    while(index < MAX_FILES)
    {
        Filenames[index++].crc32 = "";
    }
}

//#############################################################################################

void Dir_func()
{
    String Fname1, Fname2;
    int index = 0;
    Directory();
    webpage  = HTML_Header();
    webpage += "<h3>Filing System Content</h3><br>";
    if(numfiles > 0)
    {
        webpage += "<table class='center'>";
        webpage += "<tr><th>File Name</th><th>File Size</th><th>CRC32</th><th class='sp'></th><th>File Name</th><th>File Size</th><th>CRC32</th></tr>";
        while(index < numfiles)
        {
            Fname1 = Filenames[index].filename;
            webpage += "<tr>";
            webpage += "<td style = 'width:20%'>" + Fname1 + "</td>";
            webpage += "<td style = 'width:10%'>" + Filenames[index].fsize + "</td>";
            webpage += "<td style = 'width:10%'>" + Filenames[index].crc32 + "</td>"; // CRC32 eklendi
            webpage += "<td class='sp'></td>";

            if(index < numfiles - 1)
            {
                Fname2 = Filenames[index + 1].filename;
                webpage += "<td style = 'width:20%'>" + Fname2 + "</td>";
                webpage += "<td style = 'width:10%'>" + Filenames[index + 1].fsize + "</td>";
                webpage += "<td style = 'width:10%'>" + Filenames[index + 1].crc32 + "</td>"; // CRC32 eklendi
            }
            else
            {
                webpage += "<td colspan='4'></td>";
            }
            webpage += "</tr>";
            index = index + 2;
        }
        webpage += "</table>";
        webpage += "<p style='background-color:yellow;'><b>" + MessageLine + "</b></p>";
        MessageLine = "";
    }
    else
    {
        webpage += "<h2>File not found!</h2>";
    }
    webpage += HTML_Footer();
}

//#############################################################################################
void Directory()
{
    numfiles = 0;
    //Serial.println("SPIFFS Dizinini Tarıyor ve CRC Hesaplıyor...");

    Dir dir = SPIFFS.openDir("/");

    while(dir.next())
    {
        if(numfiles >= MAX_FILES)
        {
            break;
        }
        String fileName = dir.fileName();
        Filenames[numfiles].filename = (fileName.startsWith("/") ? fileName.substring(1) : fileName);
        Filenames[numfiles].ftype = "File";
        Filenames[numfiles].fsize = ConvBinUnits(dir.fileSize(), 1);
        if(Filenames[numfiles].crc32 == "")
        {
            unsigned long fileCRC = calculateCRC32(Filenames[numfiles].filename);
            char crcBuffer[12];
            sprintf(crcBuffer, "0x%08X", fileCRC);
            Filenames[numfiles].crc32 = String(crcBuffer);
        }
        numfiles++;
    }
    //Serial.printf("Toplam %d dosya bulundu.\n", numfiles);
}


//#############################################################################################
void UploadFileSelect()
{
    webpage = HTML_Header();
    webpage += "<h3>Select a File to [UPLOAD] to this device</h3>";
    webpage += "<form method = 'POST' action = '/handleupload' enctype='multipart/form-data'>";
    webpage += "<input type='file' name='filename'><br><br>";
    webpage += "<input type='submit' value='Upload'>";
    webpage += "</form>";
    webpage += HTML_Footer();
}

//#############################################################################################
void Format()
{
    webpage = HTML_Header();
    webpage += "<h3>*** Format Filing System on this device ***</h3>";
    webpage += "<form action='/handleformat'>";
    webpage += "<input type='radio' id='YES' name='format' value='YES'><label for='YES'>YES</label><br><br>";
    webpage += "<input type='radio' id='NO' name='format' value='NO' checked><label for='NO'>NO</label><br><br>";
    webpage += "<input type='submit' value='Format?'>";
    webpage += "</form>";
    webpage += HTML_Footer();
}

//#############################################################################################

void handleFileUpload(AsyncWebServerRequest *request, const String &filename, size_t index, uint8_t *data, size_t len, bool final)
{
    if(!index)
    {
        String file = convertExtensionToLowerCase(filename);
        if(!filename.startsWith("/")) file = "/" + convertExtensionToLowerCase(filename);
        request->_tempFile = FS.open(file, "w");
        if(!request->_tempFile) //Serial.println("Error creating file for upload...");
            start = millis();
    }
    if(request->_tempFile)
    {
        if(len)
        {
            request->_tempFile.write(data, len);
            //Serial.println("Transferred: " + String(len) + " Bytes");
        }
        if(final)
        {
            uploadsize = request->_tempFile.size();
            request->_tempFile.close();
            uploadtime = millis() - start;
            all_crc_clear();
            request->redirect("/dir");
        }
    }
}

//#############################################################################################
void File_Stream()
{
    SelectInput("Select a File to Stream", "handlestream", "filename");
}

//#############################################################################################
void File_Delete()
{
    SelectInput("Select a File to Delete", "handledelete", "filename");
}

//#############################################################################################
void Handle_File_Delete(String filename)
{
    webpage = HTML_Header();
    if(!filename.startsWith("/")) filename = "/" + filename;
    File dataFile = FS.open(filename, "r");
    if(dataFile)
    {
        FS.remove(filename);
        webpage += "<h3>File '" + filename.substring(1) + "' has been deleted</h3>";
        webpage += "<a href='/dir'>[Enter]</a><br><br>";
    }
    else
    {
        webpage += "<h3>File [ " + filename + " ] does not exist</h3>";
        webpage += "<a href='/dir'>[Enter]</a><br><br>";
    }
    webpage += HTML_Footer();
}

//#############################################################################################
void File_Rename()
{
    Directory();
    webpage = HTML_Header();
    webpage += "<h3>Select a File to [RENAME] on this device</h3>";
    webpage += "<FORM action='/renamehandler'>";
    webpage += "<table class='center'>";
    webpage += "<tr><th>File name</th><th>New Filename</th><th>Select</th></tr>";
    int index = 0;
    while(index < numfiles)
    {
        webpage += "<tr><td><input type='text' name='oldfile' style='color:blue;' value = '" + Filenames[index].filename + "' readonly></td>";
        webpage += "<td><input type='text' name='newfile'></td><td><input type='radio' name='choice'></tr>";
        index++;
    }
    webpage += "</table><br>";
    webpage += "<input type='submit' value='Enter'>";
    webpage += "</form>";
    webpage += HTML_Footer();
}

//#############################################################################################
void Handle_File_Rename(AsyncWebServerRequest *request, String filename, int Args)
{
    String newfilename;
    webpage = HTML_Header();
    for(int i = 0; i < Args; i++)
    {
        if(request->arg(i) != "" && request->arg(i + 1) == "on")
        {
            filename = request->arg(i - 1);
            newfilename = request->arg(i);
        }
    }
    if(!filename.startsWith("/")) filename = "/" + filename;
    if(!newfilename.startsWith("/")) newfilename = "/" + newfilename;
    File CurrentFile = FS.open(filename, "r");
    if(CurrentFile && filename != "/" && newfilename != "/" && (filename != newfilename))
    {
        if(FS.rename(filename, newfilename))
        {
            filename = filename.substring(1);
            newfilename = newfilename.substring(1);
            webpage += "<h3>File '" + filename + "' has been renamed to '" + newfilename + "'</h3>";
            webpage += "<a href='/dir'>[Enter]</a><br><br>";
        }
    }
    else
    {
        if(filename == "/" && newfilename == "/") webpage += "<h3>File was not renamed</h3>";
        else webpage += "<h3>New filename exists, cannot rename</h3>";
        webpage += "<a href='/rename'>[Enter]</a><br><br>";
    }
    CurrentFile.close();
    webpage += HTML_Footer();
}

//#############################################################################################
String processor(const String &var)
{
    if(var == "HELLO_FROM_TEMPLATE") return F("Hello world!");
    return String();
}

//#############################################################################################
void notFound(AsyncWebServerRequest *request)
{
    String filename;
    if(request->url().startsWith("/downloadhandler") ||
            request->url().startsWith("/streamhandler") ||
            request->url().startsWith("/deletehandler") ||
            request->url().startsWith("/renamehandler"))
    {
        if(!request->url().startsWith("/renamehandler")) filename = request->url().substring(request->url().indexOf("~/") + 1);
        start = millis();
        if(request->url().startsWith("/downloadhandler"))
        {
            //Serial.println("Download handler started...");
            MessageLine = "";
            File file = FS.open(filename, "r");
            String contentType = getContentType("download");
            AsyncWebServerResponse *response = request->beginResponse(contentType, file.size(), [file](uint8_t *buffer, size_t maxLen, size_t total) mutable -> size_t
            {
                return file.read(buffer, maxLen);
            });
            response->addHeader("Server", "ESP Async Web Server");
            request->send(response);
            downloadtime = millis() - start;
            downloadsize = GetFileSize(filename);
        }
        if(request->url().startsWith("/streamhandler"))
        {
            //Serial.println("Stream handler started...");
            String ContentType = getContentType(filename);
            AsyncWebServerResponse *response = request->beginResponse(FS, filename, ContentType);
            request->send(response);
            downloadsize = GetFileSize(filename);
            downloadtime = millis() - start;
            StreamFilename = filename;
        }
        if(request->url().startsWith("/deletehandler"))
        {
            //Serial.println("Delete handler started...");
            Handle_File_Delete(filename);
            all_crc_clear();
            request->send(200, "text/html", webpage);
        }
        if(request->url().startsWith("/renamehandler"))
        {
            Handle_File_Rename(request, filename, request->args());
            request->send(200, "text/html", webpage);
        }
    }
    else
    {
        Page_Not_Found();
        request->send(200, "text/html", webpage);
    }
}

//#############################################################################################

void Handle_File_Download()
{
    String filename = "";
    int index = 0;
    Directory();
    webpage = HTML_Header();
    webpage += "<h3>Select a File to Download</h3>";
    webpage += "<table>";
    webpage += "<tr><th>File Name</th><th>File Size</th><th>CRC32</th></tr>";
    while(index < numfiles)
    {
        webpage += "<tr><td><a href='" + Filenames[index].filename + "'></a><td>" + Filenames[index].fsize + "</td></tr>";
        webpage += "<tr><td style = 'width:10%'>" + Filenames[index].crc32 + "</td></tr>";
        index++;
    }
    webpage += "</table>";
    webpage += "<p>" + MessageLine + "</p>";
    webpage += HTML_Footer();
}

//#############################################################################################
String getContentType(String filenametype)
{
    if(filenametype == "download")
    {
        return "application/octet-stream";
    }
    else if(filenametype.endsWith(".txt"))
    {
        return "text/plain";
    }
    else if(filenametype.endsWith(".htm"))
    {
        return "text/html";
    }
    else if(filenametype.endsWith(".html"))
    {
        return "text/html";
    }
    else if(filenametype.endsWith(".css"))
    {
        return "text/css";
    }
    else if(filenametype.endsWith(".js"))
    {
        return "application/javascript";
    }
    else if(filenametype.endsWith(".png"))
    {
        return "image/png";
    }
    else if(filenametype.endsWith(".gif"))
    {
        return "image/gif";
    }
    else if(filenametype.endsWith(".jpg"))
    {
        return "image/jpeg";
    }
    else if(filenametype.endsWith(".ico"))
    {
        return "image/x-icon";
    }
    else if(filenametype.endsWith(".xml"))
    {
        return "text/xml";
    }
    else if(filenametype.endsWith(".pdf"))
    {
        return "application/x-pdf";
    }
    else if(filenametype.endsWith(".zip"))
    {
        return "application/x-zip";
    }
    else if(filenametype.endsWith(".gz"))
    {
        return "application/x-gzip";
    }
    return "text/plain";
}

//#############################################################################################
void Select_File_For_Function(String title, String function)
{
    String Fname1, Fname2;
    int index = 0;
    Directory();
    webpage = HTML_Header();
    webpage += "<h3>Select a File to " + title + " from this device</h3>";
    webpage += "<table class='center'>";
    webpage += "<tr><th>File Name</th><th>File Size</th><th>CRC32</th><th class='sp'></th><th>File Name</th><th>File Size</th><th>CRC32</th></tr>";
    while(index < numfiles)
    {
        Fname1 = Filenames[index].filename;
        Fname2 = Filenames[index + 1].filename;
        if(Fname1.startsWith("/")) Fname1 = Fname1.substring(1);
        if(Fname2.startsWith("/")) Fname2 = Fname2.substring(1);
        webpage += "<tr>";
        webpage += "<td style='width:25%'><button><a href='" + function + "~/" + Fname1 + "'>" + Fname1 + "</a></button></td><td style = 'width:10%'>" + Filenames[index].fsize + "</td>";
        webpage += "<td style = 'width:10%'>" + Filenames[index].crc32 + "</td>";
        webpage += "<td class='sp'></td>";
        if(index < numfiles - 1)
        {
            webpage += "<td style='width:25%'><button><a href='" + function + "~/" + Fname2 + "'>" + Fname2 + "</a></button></td><td style = 'width:10%'>" + Filenames[index + 1].fsize + "</td>";
            webpage += "<td style = 'width:10%'>" + Filenames[index + 1].crc32 + "</td>";
        }
        webpage += "</tr>";
        index = index + 2;
    }
    webpage += "</table>";
    webpage += HTML_Footer();
}


//#############################################################################################
void SelectInput(String Heading, String Command, String Arg_name)
{
    webpage = HTML_Header();
    webpage += "<h3>" + Heading + "</h3>";
    webpage += "<form action='/" + Command + "'>";
    webpage += "Filename: <input type='text' name='" + Arg_name + "'><br><br>";
    webpage += "<input type='submit' value='Enter'>";
    webpage += "</form>";
    webpage += HTML_Footer();
}

//#############################################################################################
int GetFileSize(String filename)
{
    int filesize;
    File CheckFile = FS.open(filename, "r");
    filesize = CheckFile.size();
    CheckFile.close();
    return filesize;
}

//#############################################################################################
void Home()
{
    webpage = HTML_Header();
    webpage += "<h1>Home Page</h1>";
    webpage += "<h2>Programmer WebServer</h2>";
    webpage += "<img src = 'icon' alt='icon'>";
    webpage += HTML_Footer();
}

//#############################################################################################
void LogOut()
{
    webpage = HTML_Header();
    webpage += "<h1>Log Out</h1>";
    webpage += "<h4>You have now been logged out...</h4>";
    webpage += "<h4>NOTE: On most browsers you must close all windows for this to take effect...</h4>";
    webpage += HTML_Footer();
}

//#############################################################################################
void Page_Not_Found()
{
    webpage = HTML_Header();
    webpage += "<div class='notfound'>";
    webpage += "<h1>Sorry</h1>";
    webpage += "<p>Error 404 - Page Not Found</p>";
    webpage += "</div><div class='left'>";
    webpage += "<p>The page you were looking for was not found, it may have been moved or is currently unavailable.</p>";
    webpage += "<p>Please check the address is spelt correctly and try again.</p>";
    webpage += "<p>Or click <b><a href='/'>[Here]</a></b> for the home page.</p></div>";
    webpage += HTML_Footer();
}

//#############################################################################################
void Display_System_Info()
{
    FSInfo fs_info;
    SPIFFS.info(fs_info); // Get filesystem info
    if(WiFi.scanComplete() == -2) WiFi.scanNetworks(true, false);
    webpage = HTML_Header();
    webpage += "<h3>System Information</h3>";
    webpage += "<h4>Transfer Statistics</h4>";
    webpage += "<table class='center'>";
    webpage += "<tr><th>Last Upload</th><th>Last Download/Stream</th><th>Units</th></tr>";
    webpage += "<tr><td>" + ConvBinUnits(uploadsize, 1) + "</td><td>" + ConvBinUnits(downloadsize, 1) + "</td><td>File Size</td></tr>";
    webpage += "<tr><td>" + ConvBinUnits((float)uploadsize / uploadtime * 1024.0, 1) + "/Sec</td>";
    webpage += "<td>" + ConvBinUnits((float)downloadsize / downloadtime * 1024.0, 1) + "/Sec</td><td>Transfer Rate</td></tr>";
    webpage += "</table>";
    webpage += "<h4>Filing System</h4>";
    webpage += "<table class='center'>";
    webpage += "<tr><th>Total Space</th><th>Used Space</th><th>Free Space</th><th>Number of Files</th></tr>";
    webpage += "<tr><td>" + ConvBinUnits(fs_info.totalBytes, 1) + "</td>";
    webpage += "<td>" + ConvBinUnits(fs_info.usedBytes, 1) + "</td>";
    webpage += "<td>" + ConvBinUnits(fs_info.totalBytes - fs_info.usedBytes, 1) + "</td>";
    webpage += "<td>" + (numfiles == 0 ? "Pending Dir or Empty" : String(numfiles)) + "</td></tr>";
    webpage += "</table>";
    webpage += "<h4>CPU Information</h4>";
    webpage += "<table class='center'>";
    webpage += "<tr><th>Parameter</th><th>Value</th></tr>";
    webpage += "<tr><td>Chip ID</td><td>" + String(ESP.getChipId(), HEX) + "</td></tr>";
    webpage += "<tr><td>Flash Memory Size</td><td>" + String(ESP.getFlashChipSize() / (1024 * 1024)) + " MB</td></tr>";
    webpage += "<tr><td>Current Free RAM</td><td>" + ConvBinUnits(ESP.getFreeHeap(), 1) + "</td></tr>";
    webpage += "</table>";
    webpage += "<h4>Network Information</h4>";
    webpage += "<table class='center'>";
    webpage += "<tr><th>Parameter</th><th>Value</th></tr>";
    webpage += "<tr><td>LAN IP Address</td><td>" + String(WiFi.localIP().toString()) + "</td></tr>";
    webpage += "<tr><td>Network Adapter MAC Address</td><td>" + String(WiFi.BSSIDstr()) + "</td></tr>";
    webpage += "<tr><td>WiFi SSID</td><td>" + String(WiFi.SSID()) + "</td></tr>";
    webpage += "<tr><td>WiFi RSSI</td><td>" + String(WiFi.RSSI()) + " dB</td></tr>";
    webpage += "<tr><td>WiFi Channel</td><td>" + String(WiFi.channel()) + "</td></tr>";
    webpage += "<tr><td>WiFi Encryption Type</td><td>" + EncryptionType(WiFi.encryptionType(0)) + "</td></tr>";
    webpage += "</table>";
    webpage += HTML_Footer();
}

//#############################################################################################
String ConvBinUnits(int bytes, int resolution)
{
    if(bytes < 1024)
    {
        return String(bytes) + " B";
    }
    else if(bytes < 1024 * 1024)
    {
        return String((bytes / 1024.0), resolution) + " KB";
    }
    else if(bytes < (1024 * 1024 * 1024))
    {
        return String((bytes / 1024.0 / 1024.0), resolution) + " MB";
    }
    else return "";
}

//#############################################################################################
String EncryptionType(uint8_t encryptionType)
{
    switch(encryptionType)
    {
        case ENC_TYPE_WEP:
            return "WEP";
        case ENC_TYPE_TKIP:
            return "WPA PSK";
        case ENC_TYPE_CCMP:
            return "WPA2 PSK";
        case ENC_TYPE_NONE:
            return "OPEN";
        case ENC_TYPE_AUTO:
            return "AUTO";
        default:
            return "UNKNOWN";
    }
}

//#############################################################################################
String HTML_Header()
{
    String page;
    page = "<!DOCTYPE html>";
    page += "<html lang='en'>";
    page += "<head>";
    page += "<title>Web Server</title>";
    page += "<meta charset='UTF-8'>";
    page += "<style>";
    page += "body {width:75em;margin-left:auto;margin-right:auto;font-family:Arial,Helvetica,sans-serif;font-size:16px;color:blue;background-color:#e1e1ff;text-align:center;}";
    page += "footer {padding:0.08em;background-color:cyan;font-size:1.1em;}";
    page += "table {font-family:arial,sans-serif;border-collapse:collapse;width:70%;}";
    page += "table.center {margin-left:auto;margin-right:auto;}";
    page += "td, th {border:1px solid #dddddd;text-align:left;padding:8px;}";
    page += "tr:nth-child(even) {background-color:#dddddd;}";
    page += "h4 {color:slateblue;font:0.8em;text-align:left;font-style:oblique;text-align:center;}";
    page += ".center {margin-left:auto;margin-right:auto;}";
    page += ".topnav {overflow: hidden;background-color:lightcyan;}";
    page += ".topnav a {float:left;color:blue;text-align:center;padding:0.6em 0.6em;text-decoration:none;font-size:1.3em;}";
    page += ".topnav a:hover {background-color:deepskyblue;color:white;}";
    page += ".topnav a.active {background-color:lightblue;color:blue;}";
    page += ".notfound {padding:0.8em;text-align:center;font-size:1.5em;}";
    page += ".left {text-align:left;}";
    page += ".medium {font-size:1.4em;padding:0;margin:0}";
    page += ".ps {font-size:0.7em;padding:0;margin:0}";
    page += ".sp {background-color:silver;white-space:nowrap;width:2%;}";
    page += "</style>";
    page += "</head>";
    page += "<body>";
    page += "<div class='topnav'>";
    page += "<a href='/'>&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;Home</a>";
    page += "<a href='/dir'>Directory</a>";
    page += "<a href='/upload'>Upload</a>";
    page += "<a href='/download'>Download</a>";
    page += "<a href='/stream'>Stream</a>";
    page += "<a href='/delete'>Delete</a>";
    page += "<a href='/rename'>Rename</a>";
    page += "<a href='/system'>Status</a>";
    page += "<a href='/format'>Format FS</a>"; // normalde kapalı
    page += "<a href='/logout'>[ Log-out ]&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;</a>";
    page += "</div>";
    return page;
}

//#############################################################################################
String HTML_Footer()
{
    String page;
    page += "<br><br><footer>";
    page += "<p class='medium'>&nbsp;</p>";
    page += "<p class='ps'><i>Copyright © Coşkun ERGAN 2025 Version " + Version + "</i></p>";
    page += "</footer>";
    page += "</body>";
    page += "</html>";
    return page;
}
