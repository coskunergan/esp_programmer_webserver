
#include "credentials.h"
#include <FS.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <ESPAsyncTCP.h>       // https://github.com/me-no-dev/ESPAsyncTCP
#include <ESPAsyncWebServer.h> // https://github.com/me-no-dev/ESPAsyncWebServer

#include <Arduino.h>
#include <LiquidCrystalIO.h>

// When using the I2C version, these two extra includes are always needed. Doing this reduces the memory slightly for
// users that are not using I2C.
#include <IoAbstractionWire.h>
#include <Wire.h>

// For most standard I2C backpacks one of the two helper functions below will create you a liquid crystal instance
// that's ready configured for I2C. Important Note: this method assumes a PCF8574 running at 100Khz. If otherwise
// use a custom configuration as you see in many other examples.

// If your backpack is wired RS,RW,EN then use this version
LiquidCrystalI2C_RS_EN(lcd, 0x27, false)
//LiquidCrystalI2C_EN_RS(lcd, 0x27, false)
#define FS SPIFFS

AsyncWebServer server(80);

#define MAX_FILES  500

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

String webpage, MessageLine;
fileinfo Filenames[MAX_FILES];
bool StartupErrors = false;
int start, downloadtime = 1, uploadtime = 1, downloadsize, uploadsize, uploadrate, numfiles;

void setup()
{
    Serial.begin(115200);
    while(!Serial);
    Serial.println(__FILE__);
    Wire.begin();
    lcd.begin(16, 2);
    lcd.configureBacklightPin(3);
    lcd.backlight();   
    lcd.print("hello over i2c!"); 
    lcd.setCursor(1, 1);
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid, password);
    if(WiFi.waitForConnectResult() != WL_CONNECTED)
    {
        Serial.printf("STA: Failed!\n");
        WiFi.disconnect(false);
        delay(500);
        WiFi.begin(ssid, password);
    }
    lcd.print(WiFi.localIP().toString()); 
    Serial.println("IP Address: " + WiFi.localIP().toString());
    if(WiFi.scanComplete() == -2) WiFi.scanNetworks(true);  // Complete an initial scan for WiFi networks
    if(!StartMDNSservice(ServerName))
    {
        Serial.println("Error starting mDNS Service...");
        StartupErrors = true;
    }

    if(!SPIFFS.begin())
    {
        Serial.println("Error: Unable to initialize SPIFFS!");
        return;
    }
    Serial.println("SPIFFS initialized.");

    // ##################### HOMEPAGE HANDLER ###########################
    server.on("/", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Serial.println("Home Page...");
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
        Serial.println("Downloading file...");
        Select_File_For_Function("[DOWNLOAD]", "downloadhandler");
        request->send(200, "text/html", webpage);
    });

    // ##################### UPLOAD HANDLERS ###########################
    server.on("/upload", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Serial.println("Uploading file...");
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
            Serial.print("Starting to Format Filing System...");
            FS.end();
            bool formatted = FS.format();
            if(formatted)
            {
                Serial.println(" Successful Filing System Format...");
            }
            else
            {
                Serial.println(" Formatting Failed...");
            }
        }
        request->redirect("/dir");
    });

    // ##################### STREAM HANDLER ############################
    server.on("/stream", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Serial.println("Streaming file...");
        Select_File_For_Function("[STREAM]", "streamhandler");
        request->send(200, "text/html", webpage);
    });

    // ##################### RENAME HANDLER ############################
    server.on("/rename", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Serial.println("Renaming file...");
        File_Rename();
        request->send(200, "text/html", webpage);
    });

    // ##################### DIR HANDLER ###############################
    server.on("/dir", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Serial.println("File Directory...");
        Dir_func();
        request->send(200, "text/html", webpage);
    });

    // ##################### DELETE HANDLER ############################
    server.on("/delete", HTTP_GET, [](AsyncWebServerRequest * request)
    {
        Serial.println("Deleting file...");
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
        Serial.println("System started successfully...");
    else
        Serial.println("There were problems starting all services...");
    Directory();
}

void loop()
{   
  if (Serial.available()) {
    String filename = Serial.readStringUntil('\n');
    filename.trim();
    if (filename.length() > 0) {
      Serial.println("Received filename: " + filename);
      streamFileToSerial(filename);
    }
  }
}

//#############################################################################################

void streamFileToSerial(String filename) {
  start = millis();
  if (!filename.startsWith("/")) filename = "/" + filename;
  
  File file = FS.open(filename, "r");
  if (!file) {
    Serial.println("Error: File " + filename + " not found!");
    return;
  }
  
  uint8_t buffer[256];
  while (file.available()) {
    size_t bytesRead = file.readBytes((char*)buffer, sizeof(buffer));
    Serial.write(buffer, bytesRead);
  }
  file.close();
  
  downloadsize = GetFileSize(filename);
  downloadtime = millis() - start;
  //Serial.println("Streaming completed. Size: " + String(downloadsize) + " bytes, Time: " + String(downloadtime) + " ms");
}

//#############################################################################################

unsigned long calculateCRC32(const String &filename)
{
    File file = SPIFFS.open("/" + filename, "r");
    if(!file)
    {
        return 0;
    }
    const unsigned long CRC32_POLYNOMIAL = 0xEDB88320L;
    unsigned long crc = 0xFFFFFFFFL;

    byte buffer[256];
    size_t bytesRead;

    while(file.available())
    {
        bytesRead = file.readBytes((char *)buffer, sizeof(buffer));
        for(size_t i = 0; i < bytesRead; i++)
        {
            crc ^= buffer[i];
            for(int j = 0; j < 8; j++)
            {
                if(crc & 1)
                {
                    crc = (crc >> 1) ^ CRC32_POLYNOMIAL;
                }
                else
                {
                    crc >>= 1;
                }
            }
        }
    }
    file.close();
    return crc ^ 0xFFFFFFFFL;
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
        webpage += "<h2>Dosya Bulunamadı</h2>";
    }
    webpage += HTML_Footer();
}

//#############################################################################################
void Directory()
{
    numfiles = 0;
    Serial.println("SPIFFS Dizinini Tarıyor ve CRC Hesaplıyor...");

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
        unsigned long fileCRC = calculateCRC32(Filenames[numfiles].filename);
        char crcBuffer[12];
        sprintf(crcBuffer, "0x%08X", fileCRC);
        Filenames[numfiles].crc32 = String(crcBuffer);
        numfiles++;
    }
    Serial.printf("Toplam %d dosya bulundu.\n", numfiles);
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
        String file = filename;
        if(!filename.startsWith("/")) file = "/" + filename;
        request->_tempFile = FS.open(file, "w");
        if(!request->_tempFile) Serial.println("Error creating file for upload...");
        start = millis();
    }
    if(request->_tempFile)
    {
        if(len)
        {
            request->_tempFile.write(data, len);
            Serial.println("Transferred: " + String(len) + " Bytes");
        }
        if(final)
        {
            uploadsize = request->_tempFile.size();
            request->_tempFile.close();
            uploadtime = millis() - start;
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
            Serial.println("Download handler started...");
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
            Serial.println("Stream handler started...");
            String filename = request->url().substring(request->url().indexOf("~/") + 1);
            if(!filename.startsWith("/")) filename = "/" + filename;

            File file = FS.open(filename, "r");
            if(!file)
            {
                Serial.println("Error: File " + filename + " not found!");
                webpage = HTML_Header();
                webpage += "<h3>File [ " + filename + " ] does not exist</h3>";
                webpage += "<a href='/dir'>[Enter]</a><br><br>";
                webpage += HTML_Footer();
                request->send(200, "text/html", webpage);
                return;
            }

            Serial.println("Streaming file: " + filename);
            // Dosya içeriğini seri porta raw (ham) olarak yazdır
            uint8_t buffer[256];
            while(file.available())
            {
                size_t bytesRead = file.readBytes((char *)buffer, sizeof(buffer));
                Serial.write(buffer, bytesRead); // Raw baytları seri porta yaz
            }
            file.close();

            // İstemciye orijinal akış yanıtını gönder
            String ContentType = getContentType(filename);
            AsyncWebServerResponse *response = request->beginResponse(FS, filename, ContentType);
            request->send(response);
            downloadsize = GetFileSize(filename);
            downloadtime = millis() - start;
        }
        if(request->url().startsWith("/deletehandler"))
        {
            Serial.println("Delete handler started...");
            Handle_File_Delete(filename);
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
bool StartMDNSservice(const char *Name)
{
    if(!MDNS.begin(Name))
    {
        Serial.println("MDNS Init failed");
        return false;
    }
    return true;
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
