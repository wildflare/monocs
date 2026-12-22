#pragma omp parallel for
int main(){int s=0; 
#pragma omp parallel for reduction(+:s)
for(int i=0;i<9;i++) s+=i; float a[100]; 
#pragma omp target parallel for
for(int i=0;i<100;i++) a[i]=i*2.0f; return s;}
