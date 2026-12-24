// サービスの名前の表（protodb.c）。netdb.c も使う
#pragma once
int service_port(const char *name);         // なければ -1
const char *service_name(int port);         // なければ NULL
